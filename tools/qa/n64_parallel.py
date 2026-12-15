"""ParaLLEl-N64 as the second N64 reference, beside ares-64.

Finds parallel_headless.exe (config.local.json "parallel_n64": the exe or its folder, else
EMULATOR_ROOT/ParaLLEl-N64, else Tools/Emulators/ParaLLEl-N64 above this repository), turns a
pad route (a port .ptrec recording, the --pad options of a .cmd file, or a ready --inputs
script) into its input format, runs it and scores the port's frames and sound against it.

Nearest existing: tools/qa_ares.py - drives ares-64 only, from scene manifests; its score() is
reused here.
"""
import argparse
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
from core import toolcfg
from port.tools import audio_oracle
from tools import qa_ares

EXE = "parallel_headless.exe"
# The port's N64 pad word (--pad): button bits, stick x in bits 8-15, y (positive up) in bits 0-7.
BUTTONS = {31: "A", 30: "B", 29: "Z", 28: "START", 27: "UP", 26: "DOWN", 25: "LEFT", 24: "RIGHT",
           21: "L", 20: "R", 19: "CUP", 18: "CDOWN", 17: "CLEFT", 16: "CRIGHT"}
# A recording holds host buttons (port/base/base.h). These follow console_n64.c's default binds
# in the N64 bit order above; a recording made with other binds needs its --pad route instead.
HOST_BITS = {31: 0x4, 30: 0x2, 28: 0x8, 21: 0x10000, 20: 0x20000,
             19: 0x400000, 18: 0x800000, 17: 0x1000000, 16: 0x2000000}


def locate(cfg=None):
    cfg = toolcfg.load(ROOT) if cfg is None else cfg
    value = cfg.get("parallel_n64")
    if not value and os.getenv("EMULATOR_ROOT"):
        value = Path(os.environ["EMULATOR_ROOT"]) / "ParaLLEl-N64"
    places = [Path(value)] if value else [p / "Tools/Emulators/ParaLLEl-N64" for p in (ROOT, *ROOT.parents)]
    for path in places:
        exe = path if path.suffix.lower() == ".exe" else path / EXE
        if exe.is_file():
            return exe
    raise FileNotFoundError(f'no {EXE}: set "parallel_n64" in config.local.json or EMULATOR_ROOT')


def host_mask(buttons, left, x, y):
    """The N64 pad word console_n64.c makes of one recorded host pad."""
    mask = sum(1 << bit for bit, host in HOST_BITS.items() if buttons & host)
    held = {29: left >= 128, 27: buttons & 0x10 or y < -64, 26: buttons & 0x20 or y > 64,
            25: buttons & 0x40 or x < -64, 24: buttons & 0x80 or x > 64}
    mask |= sum(1 << bit for bit, on in held.items() if on)
    return mask | (int(x * 80 / 128) & 255) << 8 | int(-y * 80 / 128) & 255


def read_ptrec(path, frames):
    """Player 1's pad changes of a "PORTREC1" recording (port/base/session.c) as VI ranges."""
    data = Path(path).read_bytes()
    if data[:8] != b"PORTREC1":
        raise ValueError(f"{path}: not a session recording")
    at = 12 + struct.unpack_from("<I", data, 8)[0]
    size = struct.unpack_from("<I", data, at)[0]
    if size % 16 or at + 4 + size > len(data):
        raise ValueError(f"{path}: damaged pad section")
    entries = [struct.unpack_from("<IIIBBbb", data, at + 4 + i) for i in range(0, size, 16)]
    ends = [e[1] for e in entries[1:]] + [frames]
    return [(vb, end, host_mask(buttons, left, x, y))
            for (_, vb, buttons, left, _, x, y), end in zip(entries, ends)]


def read_pads(route, frames):
    """[(first VI, end VI, pad word)] from a .ptrec, a .cmd, or --pad strings and triples."""
    if isinstance(route, (str, os.PathLike)):
        if str(route).lower().endswith(".ptrec"):
            return read_ptrec(route, frames)
        route = re.findall(r"--pad['\",\s]+(\d+-\d+:[0-9a-fA-F]+)",
                           Path(route).read_text(encoding="utf-8", errors="replace"))
        if not route:
            raise ValueError("no --pad options in the route file")
    return [tuple(p) for p in (qa_ares.route([p])[0] if isinstance(p, str) else p for p in route)]


def stick(byte):
    value = ((byte + 128) & 255) - 128
    return max(-32767, min(32767, value * 410))


def to_inputs(pads, frames):
    """parallel_headless's rows, "frame stickX stickY buttons" with stick up positive. The port
    holds a range on first <= VI < end, the last range winning; runner frame n is VI n-1."""
    rows, last = [], "0 0"
    for frame in range(1, frames + 1):
        mask = next((m for a, b, m in reversed(pads) if a <= frame - 1 < b), 0)
        names = [name for bit, name in BUTTONS.items() if mask & (1 << bit)]
        state = " ".join([str(stick(mask >> 8)), str(stick(mask))] + names)
        if state != last:
            rows.append(f"{frame} {state}\n")
            last = state
    return "".join(rows)


def run(rom, frames, out, shots=(), route=None, gfx="angrylion", sound=True, timeout=900):
    """Run one route from cold boot. Returns ({frame: PNG}, WAV or None)."""
    exe, out = locate(), Path(out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    shots = sorted(set(shots))
    pngs = {n: out / f"frame_{n}.png" for n in shots}
    wav = out / "audio.wav" if sound else None
    for stale in filter(None, (*pngs.values(), wav)):
        stale.unlink(missing_ok=True)
    args = [str(exe), "--rom", str(Path(rom).resolve()), "--frames", str(frames), "--gfx", gfx, "--out-dir", str(out)]
    if shots:
        args += ["--shot-frames", ",".join(map(str, shots))]
    if wav:
        args += ["--wav", str(wav)]
    if route is not None:
        if str(route).lower().endswith(".txt"):
            script = Path(route).resolve()
        else:
            script = out / "inputs.txt"
            script.write_text(to_inputs(read_pads(route, frames), frames), encoding="ascii")
        args += ["--inputs", str(script)]
    with (out / "log.txt").open("w") as log:
        subprocess.run(args, cwd=out, env=dict(os.environ, TEMP=str(out), TMP=str(out)), stdout=log,
                       stderr=subprocess.STDOUT, timeout=timeout, check=True,
                       creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    for path in filter(None, (*pngs.values(), wav)):
        if not path.is_file():
            raise FileNotFoundError(f"ParaLLEl-N64 did not save {path.name}, see {out / 'log.txt'}")
    return pngs, wav


def compare_audio(native, reference):
    """Stereo levels, balance and length of the port's WAV against a reference WAV."""
    x, y = audio_oracle.load(native), audio_oracle.load(reference)
    a, b = audio_oracle.levels(x), audio_oracle.levels(y)
    return dict(rms_dbfs=round(a["rms_dbfs"], 2), rms_dbfs_ref=round(b["rms_dbfs"], 2),
                rms_delta_db=round(a["rms_dbfs"] - b["rms_dbfs"], 2),
                channel_delta_db=[round(d, 2) for d in audio_oracle.channels(x, y)],
                seconds=round(len(x) / audio_oracle.RATE, 4), seconds_ref=round(len(y) / audio_oracle.RATE, 4))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rom", required=True)
    parser.add_argument("--frames", type=int, required=True)
    parser.add_argument("--out-dir", required=True)
    parser.add_argument("--shot-frames", default="", help="comma-separated runner frames")
    parser.add_argument("--inputs", help=".ptrec, .cmd with --pad options, or a parallel_headless .txt script")
    parser.add_argument("--gfx", choices=("angrylion", "parallel"), default="angrylion")
    parser.add_argument("--wav", action="store_true", help="save audio.wav in --out-dir")
    parser.add_argument("--port-shot", action="append", default=[], metavar="FRAME=PNG")
    parser.add_argument("--port-wav")
    parser.add_argument("--timeout", type=int, default=900)
    args = parser.parse_args()
    port = {int(n): path for n, path in (s.split("=", 1) for s in args.port_shot)}
    shots = {int(n) for n in args.shot_frames.split(",") if n} | set(port)
    pngs, wav = run(args.rom, args.frames, args.out_dir, shots, args.inputs, args.gfx,
                    args.wav or bool(args.port_wav), args.timeout)
    result = dict(frames={n: qa_ares.score(path, pngs[n]) for n, path in sorted(port.items())})
    if args.port_wav:
        result["audio"] = compare_audio(args.port_wav, wav)
    print(json.dumps(result, indent=1))


if __name__ == "__main__":
    main()
