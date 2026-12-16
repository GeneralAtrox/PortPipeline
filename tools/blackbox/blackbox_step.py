"""One headless port.exe behind --step-ipc with several pads: step N vertical blanks, take pictures (in memory,
"shot_rgb": no temp file), and write the run's recording.
Nearest existing: tools/qa/vlm_step.py PipeStepper - one pad, N64 states; this one sends players 1..4's pads (the
"pads" verb) and a full-size "shot", and needs no states (the Dreamcast's are replays from boot).

The game stays frozen between calls, so a decision costs no game time and nothing is rebooted from frame 0.
Never kills by image name: the watchdog stops only the process this object started, by PID and its tree.
"""
from contextlib import nullcontext
import os
import struct
import subprocess
import threading
import time
from pathlib import Path

HOST_BITS = dict(C=0x1, B=0x2, A=0x4, START=0x8, UP=0x10, DOWN=0x20, LEFT=0x40, RIGHT=0x80,
                 Z=0x100, Y=0x200, X=0x400, LB=0x10000, RB=0x20000, L3=0x40000, R3=0x80000,
                 BACK=0x100000, GUIDE=0x200000, RSUP=0x400000, RSDOWN=0x800000, RSLEFT=0x1000000,
                 RSRIGHT=0x2000000, SHARE=0x4000000)
HOST_BITS.update(SELECT=HOST_BITS['BACK'], WHITE=HOST_BITS['LB'], BLACK=HOST_BITS['RB'])
STICK = dict(LEFT=(-128, 0), RIGHT=(127, 0), UP=(0, -128), DOWN=(0, 127))
CAMERA = {prefix + d: xy for d, xy in STICK.items() for prefix in ('CAM_', 'RS', 'C_')}
TRIGGERS = {'L', 'LT', 'R', 'RT'}
# Guide validation uses HOST_BITS as the supported name set. Analog-only inputs have no button bit.
HOST_BITS.update({name: 0 for name in TRIGGERS | {'LS' + d for d in STICK}})
HOST_BITS.update({name: HOST_BITS['RS' + d] for d in STICK for name in ('CAM_' + d, 'C_' + d)})
NO_WINDOW = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
HOST_PAD = struct.Struct('<IBBbb')            # legacy HostPad: buttons, l, r, x, y
PAD = struct.Struct('<IBBbbbb')               # adds signed rx, ry, separate from HostPad in the kit
REQUEST = struct.Struct('<16sII')             # verb, frames, payload bytes; then HOST_PAD
FAIL = 0xffffffff
# No window, no real input, no user settings, no sound device.
BASE_FLAGS = ('--headless', '--no-dialog', '--live-input', 'off', '--settings', 'none', '--present', 'tick',
              '--record', 'off', '--audio', 'off',
              '--seconds', '0')   # the game's own wall-clock watchdog off: StepGame bounds every call instead
FLAGS = BASE_FLAGS + ('--fixed-clock', '1')
# What a console's run adds, and the option that names its disc. The Xbox needs its deterministic scheduler for two
# runs of the same pads to agree; the Xbox 360's fixed clock does not give a run, so it steps on the real one.
CONSOLES = dict(dreamcast=('--disc', ()), saturn=('--disc', ()), gamecube=('--iso', ()), gba=('--rom', ()),
                xbox=('--iso', ('--xbox-deterministic', '1')), xbox360=('--image', ()))
CONSOLES.update(dc=CONSOLES['dreamcast'], dreamcast_sh4=CONSOLES['dreamcast'], gc=CONSOLES['gamecube'],
                x360=CONSOLES['xbox360'], xbox_x86=CONSOLES['xbox'], gamecube_ppc=CONSOLES['gamecube'], gba_arm7=CONSOLES['gba'],
                saturn_sh2=CONSOLES['saturn'], xbox360_ppc=CONSOLES['xbox360'])


def console_args(console, disc=None, skip_draw=False):
    """The step run's flags for one console. skip_draw: blanks well before a step's end are not drawn (an exe or kit
    without --headless-skip-draw ignores it). Off unless asked: a game that stops rendering (a pause screen) can then
    leave the picture one render old, and it saved only about 5% on Dynamite Cop (measured 2026-12-16)."""
    option, extra = CONSOLES[console]
    clock = () if option == '--image' else ('--fixed-clock', '1')
    skip = ('--headless-skip-draw', '1') if skip_draw else ()
    return [*BASE_FLAGS, *clock, *extra, *skip, *((option, str(disc)) if disc else ())]


def pad(*names, x=0, y=0, l=0, r=0, rx=0, ry=0):
    """Signed sticks (negative up), 0..255 triggers. Named directions and triggers give full throw."""
    bits = 0
    for name in names:
        key = name.upper()
        if key in TRIGGERS:
            if key.startswith('L'):
                l = 255
            else:
                r = 255
        elif key in CAMERA:
            dx, dy = CAMERA[key]
            rx, ry = dx or rx, dy or ry
        elif key.startswith('LS'):
            dx, dy = STICK[key[2:]]
            x, y = dx or x, dy or y
        else:
            bits |= HOST_BITS[key]
    # Match input.c's RS_ON for bindings that read digital directions.
    for axis, neg, pos in ((rx, 'RSLEFT', 'RSRIGHT'), (ry, 'RSUP', 'RSDOWN')):
        if abs(axis) > 64:
            bits |= HOST_BITS[neg if axis < 0 else pos]
    return PAD.pack(bits, l, r, x, y, rx, ry)


def full_pad(data):
    if len(data) == HOST_PAD.size:
        return data + bytes(2)
    if len(data) != PAD.size:
        raise ValueError('expected an 8- or 10-byte controller state')
    return data


IDLE = pad()


class StepError(RuntimeError):
    pass


class StepGame:
    """Players are 0..3; pads(...) are held until changed. Use as a context manager."""

    def __init__(self, exe, out, disc=None, players=3, extra=(), watchdog=120.0, name=None, record=False,
                 console='dreamcast', skip_draw=False, launch=None, protocol='port'):
        self.exe, self.out = Path(exe).resolve(), Path(out).resolve()
        self.players = players
        self.watchdog = watchdog
        self.vblank = 0
        self.has_rgb = True                   # until an older exe refuses "shot_rgb"
        self.proc = self.pipe = None
        self.held = [IDLE] * players
        self.out.mkdir(parents=True, exist_ok=True)
        self.name = name or f'{os.getpid()}_{time.time_ns()}'
        self.pipe_path = rf'\\.\pipe\pg_step_{self.name}'
        self.timer = None
        self.env = {}
        if protocol not in ('guide', 'port'):
            raise ValueError('expected guide or port step protocol')
        self.guide = protocol == 'guide'
        if launch:
            self.args, self.env = launch(self.pipe_path)
            self.args[0] = str(Path(self.args[0]).resolve())
            return
        self.args = [str(self.exe), *console_args(console, disc, skip_draw), '--pads', str(players),
                     '--data-directory', str(self.out / 'data'), '--log', str(self.out / 'run.log'),
                     '--step-ipc', self.pipe_path]
        if record:
            self.args += ['--record', 'on']   # after FLAGS' "off": the last one wins
        self.args += [str(a) for a in extra]

    def __enter__(self):
        self.start()
        return self

    def __exit__(self, *_):
        self.close()

    def start(self, connect_seconds=60.0):
        tmp = self.out / 'tmp'
        tmp.mkdir(exist_ok=True)
        env = dict(os.environ, TEMP=str(tmp), TMP=str(tmp), SDL_AUDIO_DRIVER='dummy', SDL_AUDIODRIVER='dummy')
        env.update(self.env)
        self.proc = subprocess.Popen(self.args, cwd=self.exe.parent, env=env, stdout=subprocess.DEVNULL,
                                     stderr=subprocess.STDOUT, creationflags=NO_WINDOW)
        end = time.monotonic() + connect_seconds
        while True:
            try:
                self.pipe = open(self.pipe_path, 'r+b', buffering=0)
                return
            except OSError:
                if self.proc.poll() is not None or time.monotonic() > end:
                    raise StepError(f'port.exe did not open the step pipe (exit {self.proc.poll()})') from None
                time.sleep(0.1)

    def _arm(self, seconds):
        self.timer = threading.Timer(seconds, self._kill)
        self.timer.daemon = True
        self.timer.start()

    def _kill(self):
        if self.proc and self.proc.poll() is None:
            subprocess.run(['taskkill', '/PID', str(self.proc.pid), '/T', '/F'], capture_output=True,
                           creationflags=NO_WINDOW)

    def _read(self, size):
        data = bytearray()
        while len(data) < size:
            block = self.pipe.read(size - len(data))
            if not block:
                raise StepError('port.exe closed the step pipe (crash or exit); see run.log')
            data.extend(block)
        return bytes(data)

    def call(self, verb, frames=0, payload=b'', first=IDLE, seconds=None):
        """Send one command; returns the reply payload. The game's vblank count is self.vblank."""
        first = full_pad(first)
        if self.guide:
            first += bytes(2)  # guide StepPad includes two reserved bytes
        else:
            if verb in ('step', 'advance') and any(first[HOST_PAD.size:]):
                verb, payload = verb + '2', first[HOST_PAD.size:] + payload
            first = first[:HOST_PAD.size]
        self._arm(seconds or self.watchdog)
        try:
            self.pipe.write(REQUEST.pack(verb.encode(), frames, len(payload)) + first + payload)
            size, self.vblank = struct.unpack('<II', self._read(8))
            if size == FAIL:
                raise StepError(f'step IPC refused {verb}')
            return self._read(size)
        finally:
            self.timer.cancel()

    def pads(self, *pads):
        """Hold these pads for the next steps: player 1 first. Players beyond len(pads) are idle but connected."""
        held = [full_pad(p) for p in pads[:self.players]] + [IDLE] * max(0, self.players - len(pads))
        extra = held[1:]
        if self.guide:
            if extra:
                self.call('pads', payload=b''.join(p + bytes(2) for p in extra))
        elif any(any(p[HOST_PAD.size:]) for p in extra):
            self.call('pads2', payload=b''.join(extra))
        else:
            self.call('pads', payload=b''.join(p[:HOST_PAD.size] for p in extra))
        self.held = held

    def advance(self, frames):
        """Run frames vertical blanks with the held pads; no picture. Steps over 3600 are split."""
        while frames > 0:
            n = min(frames, 3600)
            self.call('advance', n, first=self.held[0], seconds=self.watchdog + n / 20)
            frames -= n
        return self.vblank

    def rgb(self, size=(640, 480)):
        """The current picture, sampled in the game to size (at most 640x480) and sent over the pipe: a PIL image,
        no file written. An exe without "shot_rgb" is served from a temporary BMP."""
        from PIL import Image
        width, height = size
        if self.has_rgb:
            try:
                return Image.frombytes('RGB', (width, height), self.call('shot_rgb', width << 16 | height))
            except StepError:
                if self.guide or self.proc is None or self.proc.poll() is not None:
                    raise
                self.has_rgb = False
        bmp = self.out / 'tmp' / 'shot.bmp'
        self.call('shot', payload=str(bmp).encode('utf-8'))
        with Image.open(bmp) as image:
            image = image.convert('RGB')
        bmp.unlink()
        return image if image.size == (width, height) else image.resize((width, height))

    def shot(self, path=None):
        """The current picture at 640x480; also saved at path if one is given."""
        image = self.rgb()
        if path:
            image.save(path)
        return image

    def emit(self, stem):
        """Write stem.ptrec, the run's recording so far (start with record=True). Call last, then close()."""
        self.call('emit', payload=str(Path(stem).resolve()).encode('utf-8'))
        return Path(str(stem) + '.ptrec')

    def step(self, frames, path=None):
        """advance(frames), then a picture if path is given."""
        self.advance(frames)
        return self.shot(path) if path else None

    def close(self):
        if self.pipe:
            if self.guide:
                try:
                    self.call('quit', seconds=10)
                except (StepError, OSError):
                    pass
            try:
                self.pipe.close()
            except OSError:
                pass
            self.pipe = None
        if self.proc:
            try:
                self.proc.wait(10)
            except subprocess.TimeoutExpired:
                self._kill()
            self.proc = None


class StepWindow:
    """Session adapter. Only input and explicit waits advance guest time."""
    reused = 0

    def __init__(self, game, route):
        self.game, self.route, self.record = game, route, None
        self.latest = {}
        self.hz = float(route.get('vblank_hz', 60))
        self.elapsed = 0

    def clock(self):
        return self.elapsed / self.hz

    def alive(self):
        return self.game.proc.poll() is None

    def think(self, freezer):
        return nullcontext()

    def describe(self):
        return dict(self.latest)

    def grab(self, since=None):
        image = self.game.rgb(self.route['_profile']['frame_size'])
        image.info['taken'] = self.clock()
        if self.record:
            self.record(image, self.clock(), self.game.vblank)
        return image

    def pause(self, seconds):
        self.send('WAIT', seconds)

    def send(self, action, hold):
        from coop_macro import buttons_for
        frames = round(hold * self.hz)
        if frames > 0:
            self.game.pads(pad(*buttons_for(self.route, action)))
            self.game.advance(frames)
            self.elapsed += frames
