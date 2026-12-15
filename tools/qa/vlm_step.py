"""Frozen-clock N64 backends for the explorer: state files per move, or one --step-ipc process.
Nearest existing: tools/qa/n64_parallel.py - drives an oracle core headless, not the port.

Both take a Move from vlm_steer and keep the moves made, so a replay tape can be written.
"""
import contextlib
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import zlib

if __package__:
    from .vlm_steer import Pulse
else:
    from vlm_steer import Pulse

# No window, no real input, no user settings.
FLAGS = ("--headless", "--no-dialog", "--live-input", "off", "--settings", "none",
         "--present", "tick", "--fixed-clock", "1", "--size", "320x240", "--aspect", "fit")
NO_WINDOW = getattr(subprocess, "CREATE_NO_WINDOW", 0)
FAILED = ("fall", "stall")


def quiet_env(temp):
    Path(temp).mkdir(parents=True, exist_ok=True)
    return dict(os.environ, TEMP=str(temp), TMP=str(temp), SDL_AUDIO_DRIVER="dummy", SDL_AUDIODRIVER="dummy")


def tape(path, start, moves):
    # The boot pad read precedes --state-load 1:FILE. Reads resume at start.
    entry = struct.Struct("<IIIBBbb")
    data = bytearray(entry.pack(0, 0, 0, 0, 0, 0, 0))
    vi = start
    for move in moves:
        for frames, buttons, x, y in move.pulses:
            data.extend(entry.pack(1 + vi - start, vi, buttons, 0, 0, x, y))
            vi += frames
    path.write_bytes(struct.pack("<8sII", b"PORTREC1", 0, len(data)) + data +
                     struct.pack("<5I", 0, 0, 0, 1 + vi - start, vi))
    return vi


def rdram(path):
    """(VI, guest RAM) of a checked N64 state file."""
    data = Path(path).read_bytes()
    if data[:8] != b"PGSTATE\0" or hashlib.sha256(data[:-32]).digest() != data[-32:]:
        raise ValueError(f"invalid state {path}")
    at = struct.unpack_from("<I", data, 12)[0]
    vi = struct.unpack_from("<I", data, at - 20)[0]
    while at < len(data) - 32:
        tag, size = struct.unpack_from("<8s4xI", data, at)
        at += 16
        if tag == b"RDRAM\0\0\0":
            return vi, data[at:at+size]
        at += (size + 3) & ~3
    raise ValueError("missing RDRAM")


def state(path, watch):
    vi, ram = rdram(path)
    return vi, {k: struct.unpack_from(fmt, ram, addr & 0x1fffffff)[0] for k, (addr, fmt) in watch.items()}


class StateStepper:
    """One process per move, carried by state files."""

    def __init__(self, args, watch):
        self.a, self.watch = args, watch
        self.data = args.out / "data"
        self.path = args.seed
        self.start, self.ram = state(args.seed, watch)
        self.vi = self.start
        self.moves = []

    def checkpoint(self):
        self.saved = self.path, self.vi, self.ram, len(self.moves)

    def backtrack(self):
        self.path, self.vi, self.ram, length = self.saved
        del self.moves[length:]

    def step(self, move, dest, look=True):
        a = self.a
        replay = dest.with_suffix(".ptrec")
        end = tape(replay, self.vi, [move])
        slot = self.data / "states/slot1.state"
        slot.parent.mkdir(parents=True, exist_ok=True)
        if slot.exists():
            raise FileExistsError(slot)
        cmd = [a.exe, *FLAGS, "--record", "off", "--data-directory", self.data, "--replay", replay,
               "--frames", str(end), "--state-load", f"1:{self.path}", "--state-save", f"{end}:1",
               "--shot", f"{end},{dest}", "--log", dest.with_suffix(".log")]
        cmd += ["--save-dir", a.saves] if a.saves else ["--volatile"]
        if getattr(a, "disc", None):
            cmd += ["--disc", a.disc]
        result = subprocess.run(cmd, cwd=a.exe.parent, env=quiet_env(a.out / "tmp"), stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=90, text=True, check=True,
                                creationflags=NO_WINDOW)
        if (f"restored VI {self.vi}\n" not in result.stdout or "out of step" in result.stdout
                or "cannot open" in result.stdout or not dest.is_file()):
            raise RuntimeError(result.stdout)
        self.path = dest.with_suffix(".state")
        slot.replace(self.path)
        self.vi, self.ram = state(self.path, self.watch)
        if self.vi != end:
            raise ValueError("unexpected VI")
        self.moves.append(move)
        return True

    def emit(self, base):
        tape(base.with_suffix(".ptrec"), self.start, self.moves)
        shutil.copyfile(self.path, base.with_suffix(".state"))

    def close(self):
        pass


def png(rgb):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    rows = b"".join(b"\0" + rgb[i:i+960] for i in range(0, 230400, 960))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", 320, 240, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows, 2)) + chunk(b"IEND", b""))


class PipeStepper:
    """One frozen process behind --step-ipc. guard(seconds) bounds each exchange."""

    def __init__(self, args, watch, guard=None):
        self.guard = guard or (lambda seconds=None: contextlib.nullcontext())
        self.pipe = open(args.step_ipc, "r+b", buffering=0)
        self.watch = watch
        self.moves, self.mark = [], 0
        self.call("load", path=args.seed, seconds=60)
        self.call("read_ram")
        self.start = self.vi

    def call(self, name, pulse=Pulse(0), path=None, seconds=15):
        fields = self.watch if name in ("step", "advance", "read_ram") else {}
        payload = b"".join(struct.pack("<II", a, struct.calcsize(f)) for a, f in fields.values())
        if path:
            payload = str(path).encode()
        n, buttons, x, y = pulse
        request = struct.pack("<16sIIIBBbb", name.encode(), n, len(payload), buttons, 0, 0, x, y)

        def read(size):
            data = bytearray()
            while len(data) < size:
                block = self.pipe.read(size - len(data))
                if not block:
                    raise EOFError(name)
                data.extend(block)
            return data

        with self.guard(seconds):
            self.pipe.write(request + payload)
            size, self.vi = struct.unpack("<II", read(8))
            if size == 0xffffffff:
                raise RuntimeError(f"step IPC rejected {name}")
            data = read(size)
        if fields:
            pos, self.ram = 0, {}
            for key, (_, fmt) in fields.items():
                self.ram[key] = struct.unpack_from(fmt, data, pos)[0]
                pos += struct.calcsize(fmt)
            return data[pos:]

    def checkpoint(self):
        self.call("checkpoint")
        self.mark = len(self.moves)

    def backtrack(self):
        self.call("backtrack")
        self.call("read_ram")
        del self.moves[self.mark:]

    def step(self, move, dest, look=True):
        """Every pulse but the last advances unseen. look (or look(ram) just before the last
        pulse) asks for its picture. Returns whether dest was written."""
        self.moves.append(move)
        for i, pulse in enumerate(move.pulses):
            want = i == len(move.pulses) - 1 and bool(look(self.ram) if callable(look) else look)
            rgb = self.call("step" if want else "advance", pulse)
        if want:
            dest.write_bytes(png(rgb))
        return want

    def emit(self, base):
        self.call("emit", path=base, seconds=60)

    def close(self):
        self.pipe.close()
