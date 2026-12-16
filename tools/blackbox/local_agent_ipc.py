"""Client of a live port's agent pipe (port/base/live_agent_ipc.h): \\\\.\\pipe\\pg_agent_<PID>.
Nearest existing: tools/qa/vlm_step.py - drives the frozen --step-ipc pipe a step at a time; this pipe never stops the
game, so the client sends leased pads, reads the newest thumbnail and keeps a 500 ms heartbeat.

  py -3.12 tools/blackbox/local_agent_ipc.py --pid PID --telemetry [--data-dir DIR]
  py -3.12 tools/blackbox/local_agent_ipc.py --pid PID --capture scene_dump|qasnap --reason "..." [--data-dir DIR]
A busy pipe (a session's worker holds it) is read through the worker's files in <data dir>/logs instead:
agent_telemetry.json (rewritten each second) and agent_capture_request.json (picked up within a beat).
"""
import argparse
import base64
import io
import json
import os
import struct
import sys
import threading
import time
from pathlib import Path

PROTO = 1
PEEK = 0x10000
REFUSED = 0xFFFFFFFF
F_ACTIVE, F_PAUSED, F_DIRECTOR, F_HUMAN_PAUSE, F_TRIPPED, F_COOP_OPEN = 1, 2, 4, 8, 0x100, 0x200
LEASE_MAX = 90
BITS = dict(C=0x1, B=0x2, A=0x4, START=0x8, UP=0x10, DOWN=0x20, LEFT=0x40, RIGHT=0x80, Z=0x100, Y=0x200, X=0x400,
            LB=0x10000, RB=0x20000, L3=0x40000, R3=0x80000, BACK=0x100000)
TRIGGERS = dict(L=0, R=1)
PAD = struct.Struct('<IBBbbbbH')       # LivePad, 12 bytes
REQ = struct.Struct('<16sII')          # LiveAgentReq, 24 bytes
RESP = struct.Struct('<III')           # LiveAgentResp, 12 bytes


class PipeRefused(RuntimeError):
    pass


def pipe_name(pid):
    return r'\\.\pipe\pg_agent_%d' % int(pid)


def flags_text(flags):
    state = 'active' if flags & F_ACTIVE else 'paused' if flags & F_PAUSED else 'stopped'
    extra = [w for bit, w in ((F_DIRECTOR, 'director'), (F_HUMAN_PAUSE, 'human-pause'), (F_TRIPPED, 'human-tripped'),
                              (F_COOP_OPEN, 'coop-join-open')) if flags & bit]
    return f"{state} {(flags >> 4) & 0xF}P" + (' ' + ' '.join(extra) if extra else '')


def pad_bytes(names, hold_vb):
    """One seat's LivePad from input names (A, X, UP, RIGHT, L, R, ...): directions press the d-pad and the stick."""
    buttons, lt, rt, lx, ly = 0, 0, 0, 0, 0
    for name in names:
        if name in TRIGGERS:
            lt, rt = (255, rt) if name == 'L' else (lt, 255)
            continue
        buttons |= BITS.get(name, 0)
        lx = -128 if name == 'LEFT' else 127 if name == 'RIGHT' else lx
        ly = -128 if name == 'UP' else 127 if name == 'DOWN' else ly
    return PAD.pack(buttons, lt, rt, lx, ly, 0, 0, max(0, min(int(hold_vb), LEASE_MAX)))


def jpeg_url(rgb, w, h, size=(256, 192), quality=80):
    """RGB24 bytes to a data: URL the model reads (in memory, nothing written)."""
    from PIL import Image
    image = Image.frombytes('RGB', (w, h), rgb)
    if size and image.size != tuple(size):
        image = image.resize(size)
    out = io.BytesIO()
    image.save(out, 'JPEG', quality=quality)
    return 'data:image/jpeg;base64,' + base64.b64encode(out.getvalue()).decode()


class AgentPipe:
    """One client. Every request takes the lock, so the heartbeat thread and the session share the pipe."""

    def __init__(self, name, wait_s=10.0):
        self.name, self.lock = name, threading.Lock()
        self.flags = self.vblank = 0
        self.fh = None
        deadline = time.monotonic() + wait_s
        while True:
            try:
                self.fh = open(name, 'r+b', buffering=0)
                break
            except OSError as e:
                if time.monotonic() > deadline:
                    raise ConnectionError(f'{name}: {e}') from e
                time.sleep(0.1)
        self._beat = None

    def _read(self, n):
        out = bytearray()
        while len(out) < n:
            chunk = self.fh.read(n - len(out))
            if not chunk:
                raise ConnectionError('the agent pipe closed')
            out += chunk
        return bytes(out)

    def call(self, verb, arg=0, payload=b''):
        if isinstance(payload, str):
            payload = payload.encode()
        with self.lock:
            self.fh.write(REQ.pack(verb.encode(), arg, len(payload)) + payload)
            length, self.vblank, self.flags = RESP.unpack(self._read(RESP.size))
            if length == REFUSED:
                raise PipeRefused(verb)
            return self._read(length) if length else b''

    def hello(self, peek=False, info=None):
        return json.loads(self.call('hello', PROTO | (PEEK if peek else 0), json.dumps(info or {})) or b'{}')

    def ping(self, detail=''):
        self.call('ping', 0, detail.encode()[:48])

    def get_frame(self, last_seen=0):
        """(w, h, frame id, RGB24 bytes), or None while the newest frame is the one already seen."""
        data = self.call('get_frame', last_seen)
        if not data:
            return None
        w, h, frame = struct.unpack_from('<HHI', data)
        return w, h, frame, data[8:8 + w * h * 3]

    def get_telemetry(self):
        return json.loads(self.call('get_telemetry') or b'{}')

    def set_pads(self, seats):
        """seats: {seat 0..3: (input names, hold_vb)}. Seats left out keep their running lease."""
        mask, body = 0, b''
        for s in range(4):
            names, hold = seats.get(s, ((), 0))
            mask |= (1 << s) if s in seats else 0
            body += pad_bytes(names, hold)
        if mask:
            self.call('set_pads', mask, body)

    def capture(self, kind, reason=''):
        return self.call('capture', 2 if kind == 'qasnap' else 1, reason.encode()[:120]).decode()

    def detach(self):
        try:
            self.call('detach')
        except (OSError, ConnectionError, PipeRefused):
            pass

    def heartbeat(self, detail=lambda: '', every=0.5):
        """A daemon thread pinging every 500 ms, so a busy model never lets the 1.5 s watchdog fire."""
        def run():
            while self.fh:
                try:
                    self.ping(detail())
                except (OSError, ConnectionError, PipeRefused, ValueError):
                    return
                time.sleep(every)
        self._beat = threading.Thread(target=run, daemon=True)
        self._beat.start()

    def close(self):
        fh, self.fh = self.fh, None
        if fh:
            with self.lock:
                fh.close()


def snapshot_path(data_dir, name):
    return Path(data_dir) / 'logs' / name


def write_atomic(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix('.tmp')
    tmp.write_text(text, encoding='utf-8')
    os.replace(tmp, path)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument('--pid', type=int, required=True)
    ap.add_argument('--pipe')
    ap.add_argument('--telemetry', action='store_true')
    ap.add_argument('--capture', choices=['scene_dump', 'qasnap'])
    ap.add_argument('--reason', default='manual capture')
    ap.add_argument('--data-dir', help="the game's data folder, for a pipe a session's worker holds")
    a = ap.parse_args(argv)
    try:
        pipe = AgentPipe(a.pipe or pipe_name(a.pid), wait_s=1.0)
    except ConnectionError as e:
        if not a.data_dir:
            print(f'{e}; a running session holds the pipe: pass --data-dir to read its files', file=sys.stderr)
            return 2
        if a.capture:
            write_atomic(snapshot_path(a.data_dir, 'agent_capture_request.json'),
                         json.dumps(dict(kind=a.capture, reason=a.reason, at=time.time())))
            print('queued through the worker')
            return 0
        print(snapshot_path(a.data_dir, 'agent_telemetry.json').read_text(encoding='utf-8'))
        return 0
    try:
        pipe.hello(peek=True)
        if a.capture:
            print(pipe.capture(a.capture, a.reason) or 'on cooldown')
        if a.telemetry or not a.capture:
            t = pipe.get_telemetry()
            t['state'] = flags_text(pipe.flags)
            print(json.dumps(t, indent=1))
    finally:
        pipe.close()
    return 0


if __name__ == '__main__':
    sys.exit(main())
