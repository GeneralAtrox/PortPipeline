"""Record guest instruction, store and RGB streams with the headless Genesis runner.

Nearest existing: targets/genesis_m68k/build.py - records first visits and periodic video only.
The replay prefix is the checkpoint. Fresh processes restore it without shared save files.
"""
from hashlib import sha256
import os
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

from causal_probe import Frame, Store, Trace

KIT = Path(__file__).resolve().parents[1] / "targets/genesis_m68k"
IRQ, END = 0xfffffffe, 0xffffffff


def build_runner(rom, directory, native):
    """Run from an x64 MSVC environment. Keep compiler imports and artifacts isolated."""
    name = "translated.exe" if native else "interpreter.exe"
    env = dict(os.environ, CL="/DGEN_CAUSAL", PYTHONDONTWRITEBYTECODE="1")
    for key in ("CHIPS", "YM", "GENESIS_SAVE_DIR"):
        env.pop(key, None)
    subprocess.run([sys.executable, Path(__file__).resolve(), rom.resolve(), name],
                   env=env, check=True, cwd=directory)
    return directory / name


class Genesis:
    base, endian = 0xff0000, "big"
    width, height, neutral = 320, 224, 0

    def __init__(self, rom, runner, out, region=128, recording=False):
        self.rom, self.runner = rom.resolve(), runner.resolve()
        self.data = self.rom.read_bytes()
        self.out, self.region, self.recording = out, region, recording
        self.digests = {}
        self.ops = {}

    def run(self, checkpoint, inputs, patch=None):
        args = (0,)*6
        if patch:
            w = patch.store
            args = (len(checkpoint)+patch.tick-1, w.pc, w.address-self.base, w.size, w.value, patch.value)
        packet = struct.pack("<7I", len(checkpoint), *args) + checkpoint + bytes(inputs)
        env = os.environ.copy()
        for key in ("GENESIS_SAVE_DIR", "GENESIS_NEUTRAL", "GENESIS_NO_START"):
            env.pop(key, None)
        with TemporaryDirectory(dir=self.out) as scratch:
            path = Path(scratch)
            (path/"probe.in").write_bytes(packet)
            process = subprocess.run([self.runner, self.rom, "trace", str(self.region),
                                      str(len(checkpoint)+len(inputs))], cwd=path, env=env,
                                     stdout=subprocess.PIPE, text=True, check=True)
            if not self.recording and ("RAM steps=0" not in process.stdout or "ROM fallback" in process.stdout):
                raise RuntimeError("incomplete native coverage, rebuild from the recorded PC union")
            key = sha256(packet).hexdigest()
            pcs = (path/"trace").read_bytes()
            if self.recording:
                (self.out/(key+".pcs")).write_bytes(pcs)
            capture = (path/"probe.out").read_bytes()
            self.digests[key] = sha256(pcs + capture).hexdigest()
            return self.decode(capture, len(inputs))

    def decode(self, capture, ticks):
        stream = memoryview(capture).cast("I")  # little-endian x64
        index = 0

        def state():
            nonlocal index
            ram = stream[index:index+16384].tobytes()
            index += 16384
            pixels = stream[index:index+self.width*self.height].tobytes()
            index += self.width*self.height
            rgb = bytearray(3*self.width*self.height)
            rgb[::3], rgb[1::3], rgb[2::3] = pixels[2::4], pixels[1::4], pixels[::4]
            return ram, bytes(rgb)

        frames = [Frame(*state())]
        stack = []
        pending = False
        pc = None
        for _ in range(ticks):
            frame = Frame(b"", b"")
            while True:
                tag = stream[index]
                index += 1
                if tag == END:
                    break
                if tag == IRQ:
                    pc = tag
                    stack.append((None, pending))
                    pending = False
                elif tag & 0x80000000:
                    size, addr = (tag >> 24) & 7, tag & 65535
                    if size not in (1, 2, 4) or pc is None:
                        raise ValueError("malformed store")
                    value = stream[index]
                    index += 1
                    caller = stack[-1][0] if stack else None
                    if addr+size <= 65536:
                        frame.writes.append(Store(pc, self.base+addr, size, value, caller))
                    else:  # a long word straddling a work RAM mirror
                        for i, byte in enumerate(value.to_bytes(size, "big")):
                            frame.writes.append(Store(pc, self.base+((addr+i)&65535), 1, byte, caller))
                else:
                    pc = tag
                    frame.pcs[pc] += 1
                    if pending:
                        frame.calls[pc] += 1
                        stack.append((pc, False))
                        pending = False
                    if pc not in self.ops:
                        self.ops[pc] = int.from_bytes(self.data[pc:pc+2], "big")
                    op = self.ops[pc]
                    if op >> 8 == 0x61 or op & 0xffc0 == 0x4e80:  # BSR / JSR
                        pending = True
                    elif op in (0x4e75, 0x4e77) and stack:
                        stack.pop()
                    elif op == 0x4e73 and stack:  # RTE
                        _, pending = stack.pop()
            frame.ram, frame.rgb = state()
            frames.append(frame)
        if index + 1 != len(stream):
            raise ValueError("wrong capture length")
        return Trace(frames, stream[index])


if __name__ == "__main__":
    sys.path.insert(0, str(KIT))
    import build

    data = Path(sys.argv[1]).read_bytes()
    sites = [] if sys.argv[2] == "interpreter.exe" else list(build.lift(data, *Path.cwd().glob("*.pcs")))
    print(f"{len(sites)} translated sites", flush=True)
    build.build(sites, sys.argv[2], data=data, nativise="off")
