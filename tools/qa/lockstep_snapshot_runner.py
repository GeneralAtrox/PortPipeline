"""Capture a port at T and compare its next K vblanks with a paused helper.

Dreamcast replays in Flycast; --console xbox replays a GPU pack in XemuHelpers with no disc or guest code.

Nearest existing: level_sweep.py runs native scenes without a paired emulator.
The port warms up once. Its export and the helper's step counter both start at 1.
For --helper-state supply a matching emulator checkpoint at T. Dreamcast PGSTATE
stores a recording and cannot be deserialized as a Flycast checkpoint.
"""
import argparse
import hashlib
import json
import importlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

HERE = Path(__file__).resolve().parent
HEADER = struct.Struct("<8sIHHIIQIIQQQ")
CHUNK = struct.Struct("<8sIHHQII")
UMA = 1 << 26
SNAPSHOT_IDS = {"saturn": 5, "gc": 2, "x360": 4}
XBOX_TAGS = {("META", 0), ("GPU0", 0), ("RAM0", 0), ("FIFO", 0)}


def xbox_check(read, entries, meta, frames):
    """Walk GPU0, RAM0 and FIFO (port/base/qa_snapshot_xbox.h) as XemuHelpers' loader will."""
    if set(entries) != XBOX_TAGS or (meta.get("console"), meta.get("frame_span")) != ("xbox", frames):
        raise ValueError("wrong Xbox snapshot chunks or META")
    gpu = struct.unpack("<16I", read("GPU0"))
    width, height, color, zeta, cphys, cpitch = gpu[:6]
    if (gpu[11] != frames or not 0 < width <= 4096 or not 0 < height <= 4096 or color not in (3, 4, 5, 8)
            or zeta not in (1, 2) or not width * (2 if color == 3 else 4) <= cpitch <= 65535
            or cphys + cpitch * height > UMA):
        raise ValueError("invalid Xbox GPU0")
    ram = read("RAM0")
    count, = struct.unpack_from("<I", ram)
    pos = 4
    for _ in range(count):
        phys, size = struct.unpack_from("<II", ram, pos)
        pos += 8 + (size + 3 & ~3)
        if not size or phys + size > UMA or pos > len(ram):
            raise ValueError("invalid Xbox RAM0 block")
    fifo = read("FIFO")
    if pos != len(ram) or len(fifo) % 4:
        raise ValueError("Xbox RAM0 or FIFO has trailing bytes")
    pos = methods = frame = 0
    while pos < len(fifo):
        op, a, b = struct.unpack_from("<III", fifo, pos)
        pos += 12
        if op == 0 and a < 0x2000 and not a % 4:
            methods += 1
        elif op == 1 and b and a + b <= UMA and pos + (b + 3 & ~3) <= len(fifo):
            pos += b + 3 & ~3
        elif op == 2 and a == frame and b + cpitch * height <= UMA:
            frame += 1
        else:
            raise ValueError(f"invalid Xbox FIFO record at byte {pos - 12}")
    if (methods, frame) != (gpu[10], frames):
        raise ValueError("Xbox FIFO counts disagree with GPU0")
    return b""


def x360_converter():
    return importlib.import_module(".xb_fcap_to_xtr" if __package__ else "xb_fcap_to_xtr", __package__)


def snapshot_info(path, base, frames, tier, console="dreamcast"):
    """Check the seal, directory and requested timeline before starting another process."""
    with path.open("rb") as f:
        magic, ver, con, level, vb, span, rtc, n, flags, size, *_ = HEADER.unpack(f.read(64))
        full = tier == "machine"
        if ((magic, ver, con, level, vb, span) !=
                (b"QASNAP01", 1, SNAPSHOT_IDS.get(console, 3 if console == "xbox" else 1), 1 if full else 2, base, 0 if full else frames)
                or not 0 < n <= 65536 or size != path.stat().st_size or size < 96 + 32*n):
            raise ValueError("wrong QASNAP01 header or timeline")
        entries = {}
        end = 64 + 32*n
        for _ in range(n):
            name, version, encoding, region, offset, stored, raw = CHUNK.unpack(f.read(32))
            key = name.rstrip(b"\0").decode("ascii"), region
            if (version != 1 or encoding != 0 or stored != raw or not raw or key in entries
                    or offset < end or offset % 16 or offset + stored > size - 32):
                raise ValueError(f"invalid snapshot chunk {key}")
            entries[key] = offset, stored
            end = offset + stored
        f.seek(0)
        digest = hashlib.sha256()
        left = size - 32
        while left:
            block = f.read(min(left, 1 << 20))
            if not block:
                raise ValueError("short snapshot")
            digest.update(block)
            left -= len(block)
        if digest.digest() != f.read(32):
            raise ValueError("snapshot SHA-256 mismatch")
        def read(tag, region=0, limit=None):
            offset, length = entries[tag, region]
            f.seek(offset)
            return f.read(min(length, limit) if limit else length)
        meta = json.loads(read("META"))
        if (meta["schema"], meta["tier"], meta["base_vblank"]) != ("phangrade.qa_snapshot.v1", level, vb):
            raise ValueError("snapshot META disagrees with header")
        if console == "xbox":
            return rtc, xbox_check(read, entries, meta, frames)
        if console in SNAPSHOT_IDS:
            if meta.get("rtc_seed") != rtc or full != (console == "saturn"):
                raise ValueError("wrong RTC or snapshot tier")
            if full:
                sizes = {"CPU0": 92, "CPU1": 92, "RAM0": 1 << 20, "RAM1": 1 << 20,
                         "VRAM": 0x181135, "ARAM": 1 << 19, "AUD0": 4176}
                length, = struct.unpack_from("<Q", read("MMIO", limit=2498), 2490)
                if (any(entries[tag, int(tag == "RAM1")][1] != n for tag, n in sizes.items())
                        or length > 64 or entries["MMIO", 0][1] != 480423 + length or not flags & 1):
                    raise ValueError("invalid compact Saturn snapshot")
            elif meta.get("frame_span") != frames:
                raise ValueError("wrong GPU snapshot span")
            elif console == "gc":
                dff = read("FIFO", limit=128)
                if (struct.unpack_from("<II", dff) != (0x0d01f1f0, 6) or
                        struct.unpack_from("<II12xI", dff, 68) != (frames, 0, 0x1800000)):
                    raise ValueError("invalid GameCube FIFO log")
            else:
                x360_converter().check_trace(read("FIFO"), frames)
            return rtc, b""
        for i in range(span or 1):
            if entries["VRAM", i][1] != 8 << 20 or entries["ARAM", i][1] != 2 << 20:
                raise ValueError("wrong Dreamcast memory size")
            if not full and read("FIFO", i, 8) != b"DCTA\x02\0\0\0":
                raise ValueError(f"missing DCTA v2 for frame {i+1}")
            for tag in ("GPU0", "AUD0"):
                if (tag, i) not in entries:
                    raise ValueError(f"missing {tag} region {i}")
        if full and (not flags & 2 or entries["RAM0", 0][1] != 16 << 20 or
                     any((tag, 0) not in entries for tag in ("CPU0", "CPU1", "MMIO", "DISC"))):
            raise ValueError("incomplete machine snapshot")
        return rtc, read("PADS")


def slice_inputs(data, base, count, first=0):
    """Sample held buttons, triggers and both sticks. Flycast polls frame one at offset 0."""
    if data[:8] != b"PORTREC1":
        raise ValueError("expected PORTREC1 input")
    pos = 8
    def section():
        nonlocal pos
        n, = struct.unpack_from("<I", data, pos)
        pos += 4 + n
        if pos > len(data):
            raise ValueError("short PORTREC1 section")
        return data[pos-n:pos]
    _, pads, _, _, _ = (section() for _ in range(5))
    reads, end = struct.unpack_from("<II", data, pos)
    pos += 8
    others = section() if pos < len(data) else b""
    if end < base + count:
        raise ValueError("recording ends before T+K")
    def sample(blob, fmt):
        previous = {}
        events = iter(struct.iter_unpack(fmt, blob))
        event = next(events, None)
        result = bytearray()
        for frame in range(count):
            while event and event[1] <= base + frame + 1:
                if event[0] >= reads:
                    raise ValueError("invalid PORTREC1 read index")
                previous[event[3] if len(event) > 3 else 0] = event[2:]
                event = next(events, None)
            for payload in previous.values():
                result.extend(struct.pack(fmt, frame, frame + first, *payload))
        return result
    main = sample(pads, "<II8s")
    extra = sample(others, "<II8sB3s")
    return (struct.pack("<8sII", b"PORTREC1", 0, len(main)) + main +
            struct.pack("<6I", 0, 0, 0, count, count, len(extra)) + extra)


def command(args, name, argv, env=None):
    with (args.out / f"{name}.log").open("wb") as log:
        proc = subprocess.run(argv, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=args.timeout,
                              creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    if proc.returncode:
        raise ValueError(f"{name} exited {proc.returncode}, see {name}.log")


def diff(args, mode):
    argv = [sys.executable, HERE / "emu_parity_diff.py", args.out / "emu", args.out / ("video" if args.console == "gc" else "port"), "--mode", mode]
    if args.symbols:
        argv.extend(["--symbols", args.symbols])
    proc = subprocess.run(argv, capture_output=True, text=True, timeout=args.timeout)
    if proc.returncode not in (0, 1):
        raise ValueError(f"{mode} diff failed: {proc.stderr.strip()}")
    result = json.loads(proc.stdout)
    (args.out / f"diff_{mode}.json").write_text(proc.stdout, encoding="utf-8")
    return result


def capture_window(a, scene, native):
    """Saturn and 360 use the kit's absolute frame and pass dumps."""
    t, k, frames, passes = a.vblank, a.frames, native / "frames", native / "passes"
    frames.mkdir(parents=True)
    media = "--disc" if a.console == "saturn" else "--image"
    cmd = [a.port, *a.port_arg, media, a.disc, "--headless", "--live-input", "off", "--fixed-clock", "1",
           "--data-directory", a.out / "data", "--log", a.out / "game.log", "--stop-at", str(t+k),
           "--dump-frames", ",".join(str(t+i+1) for i in range(k)), "--dump-dir", frames,
           "--dump-passes", str(t+k), "--dump-passes-dir", passes]
    if a.input: cmd.extend(["--replay", a.input])
    if a.console == "saturn":
        command(a, "native", [*cmd, "--qa-emit-snapshot", f"{t}:{scene}", "--save", a.out / "save.bin"])
    else:
        env = dict(os.environ, XB_FCAP_AT=",".join(map(str, range(t, t+k))), XB_FCAP_DIR=str(a.out),
                   XB_FCAP_DRAWS="0-4294967295", FCAP_BLOBS="1000000", XB_SAVE_DIR=str(a.out / "data"))
        command(a, "native", cmd, env)
        x360_converter().convert([a.out / f"fcap_{i:05d}" for i in range(t, t+k)], scene, t)
    for i in range(1, k+1):
        (frames / f"frame_{t+i:06d}.png").rename(frames / f"frame_{i:06d}.png")
    path = passes / "passes.json"
    doc = json.loads(path.read_text(encoding="utf-8-sig"))
    if doc["frame"] != t+k:
        raise ValueError("wrong absolute pass frame")
    doc.update(frame=k, absolute_frame=t+k)
    path.write_text(json.dumps(doc), encoding="utf-8")


def run(a, report):
    t, k, out = a.vblank, a.frames, a.out
    xbox = a.console == "xbox"
    native, emu = out / "port", out / "emu"
    scene = out / ("data/states/slot1.state" if a.helper_state else "scene.qasnap")
    tape = out / "slice.ptrec"
    port = [a.port, *a.port_arg, "--disc", a.disc, "--headless", "--live-input", "off",
            "--fixed-clock", "1", "--data-directory", out / "data", "--log", out / "game.log",
            "--qa-export", native, "--qa-start-vblank", str(t), "--qa-vblanks", str(k),
            "--qa-png-every", "1", "--qa-audio", "--qa-draws", "--qa-pass-dump-frame", str(k)]
    (out / "data").mkdir()
    if a.input:
        port.extend(["--replay", a.input])
    if a.helper_state:
        if not t or not a.helper_state.is_file():
            raise ValueError("--helper-state needs an existing emulator checkpoint and T > 0")
        port.extend(["--state-save", f"{t}:1"])
    elif a.console == "gc":
        port.remove("--qa-audio")
        port.extend(["--qa-emit-snapshot", f"{t}:{scene}", "--qa-snapshot-frames", str(k)])
    elif a.console in ("saturn", "x360"):
        capture_window(a, scene, native)
    elif xbox:
        port.extend(["--qa-emit-snapshot", f"{t}:{scene}", "--qa-snapshot-frames", str(k)])
    else:
        port.extend(["--qa-dump-snapshot", f"{t}:{scene}", "--qa-snapshot-tier", a.tier,
                     "--qa-snapshot-frames", str(k)])
    if a.console not in ("saturn", "x360"):
        command(a, "native", port)
    if not scene.is_file() or not scene.stat().st_size:
        raise ValueError("port did not emit the requested checkpoint")
    gpu = not a.helper_state and a.tier == "gpupack"
    if a.helper_state:
        doc = json.loads((native / "meta.json").read_text(encoding="utf-8-sig"))
        rtc = doc["determinism"]["rtc_seed"]
    else:
        rtc, pads = snapshot_info(scene, t, k, a.tier, a.console)
    if getattr(a, "capture_only", False):
        if __package__:
            from .emu_pass_diff import inventory
        else:
            from emu_pass_diff import inventory
        entries = inventory(native).get(k)
        if not entries or not all(entry["png"].is_file() for entry in entries.values()):
            raise ValueError("missing native pass dump at requested step")
        report.update(captured=True)
        return
    if a.console in SNAPSHOT_IDS:
        helper = [a.helper, *a.helper_arg, "--qa-load-snapshot", scene, "--qa-export-dir", emu,
                  "--qa-step-frames", str(k), "--qa-pass-dump-frame", str(k)]
        if a.console == "saturn":
            if a.input:
                tape.write_bytes(slice_inputs(a.input.read_bytes(), t, k, first=1))
                helper.extend(["--qa-input", tape])
            helper.append(a.disc)
        elif a.console == "gc":
            helper.extend(["--platform=headless", "--user", out / "user", "--qa-png-every", "1", "--qa-draws"])
        else:
            helper.extend([f"--storage_root={out / 'storage'}", f"--log_file={out / 'xenia.log'}"])
            report["diagnostic"] = "XBDV geometry only, using diagnostic shaders and resolve"
        command(a, "helper", helper)
    elif xbox:  # XemuHelpers replays the pack alone: no disc, input tape or audio
        command(a, "helper", [a.helper, *a.helper_arg, "--qa-headless", "--qa-load-snapshot", scene,
                              "--qa-export-dir", emu, "--qa-rtc-seed", str(rtc), "--qa-step-frames", str(k),
                              "--qa-pass-dump-frame", str(k), "--qa-export", "meta,frames,draws,passes",
                              "--qa-capture-vblanks", str(k), "--qa-vblanks", str(k)])
    else:
        if gpu:
            tape.write_bytes(slice_inputs(pads, 0, k))
        elif a.input:
            tape.write_bytes(slice_inputs(a.input.read_bytes(), t, k))
        streams = "meta,frames,draws,audio,passes" + ("" if gpu else ",cpu,ram4k")
        helper = [a.helper, *a.helper_arg, "--qa-headless", "--qa-start-paused", "--qa-export-dir", emu,
                  "--qa-load-state" if a.helper_state else "--qa-load-snapshot", a.helper_state or scene,
                  "--qa-rtc-seed", str(rtc), "--qa-step-frames", str(k), "--qa-pass-dump-frame", str(k),
                  "--qa-export", streams, "--qa-capture-vblanks", f"1-{k}", "--qa-vblanks", f"1-{k}"]
        if tape.exists():
            helper.extend(["--qa-input", tape])
        command(a, "helper", [*helper, a.disc])
    for bundle in ((emu,) if a.console in ("saturn", "x360") else (native, emu)):
        meta = json.loads((bundle / "meta.json").read_text(encoding="utf-8-sig"))
        expected = (0, t) if a.helper_state and bundle == emu else (t,)
        if meta["vblanks_simulated"] != k or meta.get("snapshot_base_vblank", 0) not in expected:
            raise ValueError(f"{bundle}: wrong snapshot base or step count")
        if set(meta["vblanks_captured"]) != set(range(1, k+1)):
            raise ValueError(f"{bundle}: incomplete frame window")
    modes = ["passes", "frames", "draws"] if xbox else ["passes", "frames", "audio", "draws"] + ([] if gpu else ["sim"])
    if a.console in SNAPSHOT_IDS: modes = ["passes", "frames"]
    if a.console == "gc":
        # Dolphin's FIFO player reports a synthetic VI rate. Compare indexed GPU streams only.
        modes.append("draws")
        doc = json.loads((native / "meta.json").read_text(encoding="utf-8-sig"))
        if (not doc["complete"] or doc["dropped_events"] or doc["media"]["game_id"] != meta["media"]["game_id"]
                or doc["determinism"]["rtc_seed"] != rtc or meta["determinism"]["rtc_seed"] != rtc):
            raise ValueError("incomplete or mismatched GameCube capture")
        shutil.copytree(native, out / "video", ignore=shutil.ignore_patterns("meta.json", "*.bin", "vblank*"))
    errors = []
    for mode in modes:
        try:
            result = diff(a, mode)
            if mode == "passes" and {p["vblank"] for p in result["passes"]} != {k}:
                raise ValueError("helper or port captured passes at the wrong step")
        except ValueError as exc:
            errors.append(str(exc))
            continue
        report["checked"].append(mode)
        for kind, details in result["differences"].items():
            vb = details["vblank"]
            if kind == "ram4k":
                details = dict(vblank=vb, address=details["addresses"][0], pages=len(details["addresses"]))
            report["differences"][kind] = dict(details, absolute_vblank=t+vb if vb else None)
    if errors:
        raise ValueError("\n".join(errors))
    times = [r["absolute_vblank"] for r in report["differences"].values() if r["absolute_vblank"]]
    report.update(parity=not report["differences"], first_diverging_vblank=min(times, default=None))
    if a.console == "x360" and report["parity"]:
        report.update(parity=None, error=report["diagnostic"])


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__)
    for key in ("port", "helper", "disc", "out", "helper-state", "input", "symbols"):
        p.add_argument("--" + key, type=Path, required=key in ("port", "disc", "out"))
    p.add_argument("--capture-only", action="store_true", help="export and verify a native snapshot without a helper")
    p.add_argument("--vblank", "--target", type=int, required=True, help="base vblank T")
    p.add_argument("--frames", type=int, default=1, help="step count K (1..60)")
    p.add_argument("--tier", choices=("gpupack", "machine"))
    p.add_argument("--console", choices=("dreamcast", "xbox", *SNAPSHOT_IDS), default="dreamcast")
    p.add_argument("--timeout", type=int, default=300, help="seconds per command")
    for key in ("port", "helper"):
        p.add_argument(f"--{key}-arg", action="append", default=[], help="repeat for additional arguments")
    a = p.parse_args(argv)
    a.tier = a.tier or ("machine" if a.console == "saturn" else "gpupack")
    if a.console in SNAPSHOT_IDS and (a.helper_state or (a.tier == "machine") != (a.console == "saturn")):
        p.error("Saturn requires a machine snapshot, GC and X360 require GPU packs")
    if (a.capture_only and a.helper_state) or (not a.capture_only and not a.helper):
        p.error("provide --helper for comparison or use --capture-only without --helper-state")
    if a.console == "xbox" and (a.tier != "gpupack" or a.helper_state or a.input):
        p.error("--console xbox compares GPU packs only: no --tier machine, --helper-state or --input")
    if not (1 <= a.frames <= 60 and 0 <= a.vblank <= 0xffffffff-a.frames and a.timeout > 0):
        p.error("invalid frame window or timeout")
    a.out = a.out.resolve()
    if a.out.exists() and any(a.out.iterdir()):
        p.error("use a fresh output directory")
    a.out.mkdir(parents=True, exist_ok=True)
    report = dict(console=a.console, base_vblank=a.vblank, frames=a.frames, tier="state" if a.helper_state else a.tier,
                  checked=[], differences={}, parity=None)
    try:
        run(a, report)
    except (ValueError, OSError, KeyError, TypeError, struct.error, subprocess.TimeoutExpired) as exc:
        report["error"] = str(exc)
    (a.out / "summary.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    verdict = {True: "PASS", False: "DIVERGED", None: "INCOMPLETE"}[report["parity"]]
    if report.get("captured"):
        verdict = "CAPTURED"
    lines = [f"# Lockstep {verdict}", "", f"Vblanks {a.vblank+1}â€“{a.vblank+a.frames} ({report['tier']})",
             "", "Checked " + ", ".join(report["checked"])]
    for name, row in report["differences"].items():
        detail = row.get("role") or row.get("field") or row.get("address") or ""
        lines.append(f"- {name} at {row['absolute_vblank']} {detail}".rstrip())
    if report.get("diagnostic") and not report.get("error"):
        lines.append(report["diagnostic"])
    if "error" in report:
        lines.extend(["", report["error"]])
    (a.out / "summary.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    print("\n".join(lines))
    return 0 if report.get("captured") else {True: 0, False: 1, None: 2}[report["parity"]]


if __name__ == "__main__":
    sys.exit(main())
