"""Cold-boot paired QA probes using a shared single-player PORTREC1 timeline.
Nearest existing: lockstep_snapshot_runner.py - restoring the submitted GPU stream bypasses guest execution.

Dreamcast maps --watch to step-ipc and Flycast's paused QA control API.
The watch discovery boots are separate from the timed exports so the latter
include pre-trigger frames. Use --vblank [--emu-vblank] for calibrated barriers.
Timing is one-based from cold boot. Never load a snapshot or a saved game.
"""
import argparse
import base64
import contextlib
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import struct
import subprocess
import sys
import threading
import time

import numpy as np

if __package__:
    from . import ref_compare, structural_scene_diff as scene
else:
    import ref_compare
    import structural_scene_diff as scene

from port.tools import audio_oracle, ptrec_to_fcmr

EPOCH = 946684800


def save(path, doc):
    path.write_text(json.dumps(doc, indent=2, allow_nan=False), encoding="utf-8")


def timeline(tape, path):
    """Port --replay uses poll indices. --qa-pad-route follows vblanks like Flycast."""
    entries, end = ptrec_to_fcmr.read_ptrec(tape)
    data = tape.read_bytes()
    at = 8
    for _ in range(5):
        at += 4 + struct.unpack_from("<I", data, at)[0]
    if len(data) > at+8 and struct.unpack_from("<I", data, at+8)[0]:
        raise ValueError("only a single primary pad and left stick are supported")
    rows = [struct.pack("<IIBBbb", vb, *pad) for _, vb, *pad in entries]
    if not rows or not end:
        raise ValueError("empty input timeline")
    path.write_bytes(struct.pack("<I", len(rows)) + b"".join(rows))
    return end


def command(a, side, root, start, stop, discovery=False):
    native = side == "port"
    if native:
        cmd = [a.port, "--disc", a.disc, "--headless", "--no-window", "--no-dialog",
               "--live-input", "off", "--settings", "none", "--record", "off", "--addons", "off",
               "--fixed-clock", "1", "--present", "tick", "--audio", "off", "--seconds", str(a.timeout),
               "--data-directory", root / "data", "--log", root / "game.log",
               "--qa-pad-route", a.out / "route.pad", "--qa-export", root / side,
               "--qa-start-vblank", start-1, "--qa-vblanks", stop-start+1]
        if discovery:
            # Keep the QA clock enabled. Closing IPC finalizes an unbounded
            # export only after at least one completed vblank.
            cmd[-3:] = [max(0, a.watch_from-2)]
        else:
            cmd += ["--qa-png-every", 1, "--qa-draws", "--qa-audio", "--audio-dump", root / "route.wav"]
    else:
        cmd = [a.helper, "--qa-headless", "--qa-export-dir", root / side,
               "--qa-rtc-seed", a.qa_rtc_seed, "--qa-input", a.input, "--qa-stop-vblank", stop,
               "--qa-export", "meta" if discovery else "meta,frames,draws,geom,cpu,audio",
               "--qa-capture-vblanks", f"{start}-{stop}", "--qa-vblanks", f"{start}-{stop}"]
    for poke in a.poke:
        cmd += ["--qa-ram" if native else "--qa-poke", poke]
    for rule in a.vfs:
        cmd += ["--qa-vfs", rule]
    if not native:
        cmd.append(a.disc)
    return list(map(str, cmd))


@contextlib.contextmanager
def process(cmd, root, name, timeout):
    root.mkdir(exist_ok=True, parents=True)
    save(root / (name + ".argv.json"), cmd)
    log = root / (name + ".log")
    with log.open("wb") as dst:
        proc = subprocess.Popen(cmd, cwd=root, stdin=subprocess.DEVNULL, stdout=dst, stderr=subprocess.STDOUT,
                                env=dict(os.environ, TEMP=str(root), TMP=str(root)),
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        timer = threading.Timer(timeout, proc.kill)
        timer.start()
        try:
            yield proc
            if proc.wait(timeout=timeout):
                raise RuntimeError(f"{name} exited {proc.returncode}, see {log}")
        finally:
            timer.cancel()
            timer.join()
            if proc.poll() is None:
                proc.kill()
            proc.wait()


def watch_spec(text):
    match = re.fullmatch(r"((?:0x)?[0-9a-fA-F]+):u(8|16|32)=(0x[0-9a-fA-F]+|\d+)", text)
    if not match:
        raise ValueError("expected HEX_ADDR:u8|u16|u32=VALUE")
    addr, bits, value = match.groups()
    size, expected = int(bits)//8, int(value, 0)
    if expected >= 1 << int(bits) or int(addr, 16) > 0xffffffff:
        raise ValueError("watch out of range")
    return int(addr, 16), size, expected


def wait_watch(read, a, start):
    addr, size, expected = watch_spec(a.watch)
    until = a.watch_from
    while until <= a.limit:
        vb, data = read(until-start, addr, size)
        if vb != until or len(data) != size:
            raise ValueError("incomplete watch sample")
        if int.from_bytes(data, "little") == expected:
            return vb
        start, until = vb, vb+1
    raise ValueError("watch condition never reached")


def discover(a, side):
    root = a.out / "discovery"
    root.mkdir(exist_ok=True)
    (root / "data").mkdir(exist_ok=True)
    cmd = command(a, side, root, a.limit+1, a.limit+1, True)
    if side == "port":
        pipe = r"\\.\pipe\pg_step_" + secrets.token_hex(8)
        with process(cmd + ["--step-ipc", pipe], root, "native", a.timeout) as proc:
            while proc.poll() is None:
                try:
                    channel = open(pipe, "r+b", buffering=0)
                    break
                except FileNotFoundError:
                    time.sleep(.02)
            else:
                raise RuntimeError("port step IPC unavailable")
            with channel:
                def read(count, addr, size):
                    verb = b"advance" if count else b"read_ram"
                    channel.write(struct.pack("<16sII8xII", verb, count, 8, addr, size))
                    length, vb = struct.unpack("<II", channel.read(8))
                    if length != size:
                        raise ValueError("port watch rejected")
                    return vb, channel.read(size)
                first, _ = read(0, *watch_spec(a.watch)[:2])
                hit = wait_watch(read, a, first)
                if hit == 1:
                    read(1, *watch_spec(a.watch)[:2])
                return hit
    from port.tools import emu_capture
    ctl = emu_capture.Control(emu_capture.free_port(), secrets.token_hex(16))
    cmd[1:1] = ["--qa-start-paused", "--qa-control", f"tcp:127.0.0.1:{ctl.port},token={ctl.token}"]
    with process(cmd, root, "helper", a.timeout) as proc, contextlib.closing(ctl):
        emu_capture.connect(ctl, proc, time.monotonic()+a.timeout)
        def read(count, addr, size):
            result = ctl.request("step_vblanks", {"count": count}, timeout=a.timeout)
            data = ctl.request("mem_read", {"addr": addr, "len": size})
            return result["vblank"], base64.b64decode(data["base64"])
        hit = wait_watch(read, a, 0)
        ctl.request("exit")
        return hit


def align(port, emu, pv, ev, window):
    """Hold the Port anchor fixed. Rank by full-frame SSIM, then RGB MAE, then distance."""
    native = ref_compare.load(scene.frame(port, pv), crop=False).astype(float)
    y = ref_compare.gfx_oracle.luma(native)
    scores = []
    for offset in range(-window, window+1):
        ref = ref_compare.load(scene.frame(emu, ev+offset), crop=False).astype(float)
        ssim = ref_compare.gfx_oracle.ssim(y, ref_compare.gfx_oracle.luma(ref))
        scores.append(dict(offset=offset, ssim=float(ssim), mae=float(abs(native-ref).mean())))
    best = max(scores, key=lambda m: (m["ssim"], -m["mae"], -abs(m["offset"])))
    return dict(best=best, candidates=scores)


def audio(port_wav, emu_wav, pv, ev):
    """Compare up to two seconds ending at the respective cold-boot barriers."""
    clips = []
    for path, vb in ((port_wav, pv), (emu_wav, ev)):
        data = audio_oracle.load(path)
        stop = round(vb*audio_oracle.RATE*1001/60000)
        if len(data) < stop - 2*audio_oracle.RATE//60:
            raise ValueError(f"short route audio: {path}")
        clips.append(data[:stop])
    n = min(len(clips[0]), len(clips[1]), 2*audio_oracle.RATE)
    if n < audio_oracle.RATE//4:
        raise ValueError("anchor needs at least 250 ms of audio")
    lag, x, y = audio_oracle.align(*(clip[-n:] for clip in clips))
    metrics = audio_oracle.similarity(x, y)
    muted = bool(np.any(y) and not np.any(x))
    return dict(**metrics, lag_ms=lag, samples=len(x), muted=muted,
                failed=muted or metrics["spectral_median"] < .965)


def submitted(folder, first, last):
    """Find the submission behind a held display image within this capture."""
    candidate = None
    with (folder / "draws.jsonl").open(encoding="utf-8-sig") as records:
        for line in records:
            row = json.loads(line)
            if row["vblank"] > last:
                break
            if row["k"] == "draw" and row["vblank"] >= first:
                candidate = row["vblank"]
    if candidate is None:
        raise ValueError(f"no captured submission for {folder} VB {last}")
    return candidate


def score(port, emu, out, pv, ev, window=3, mode="anchored"):
    """Score already captured bundles. Both anchors here are absolute vblanks."""
    pm, em = scene.metadata(port), scene.metadata(emu)
    local = pv - pm.get("snapshot_base_vblank", 0)
    seed = pm["determinism"]["rtc_seed"]
    # The native writer advances its reported epoch by the warm-up duration.
    elapsed = pm.get("snapshot_base_vblank", 0) / pm["clocks"]["vblank_hz"]
    if em["determinism"]["rtc_seed"] != EPOCH or abs(seed-EPOCH-elapsed) > 1.1:
        raise ValueError("RTC mismatch")
    if em.get("cpu_backend") != "interpreter" or em.get("input_offset_vblank", 0):
        raise ValueError("expected interpreted cold boot without an input offset")
    match = align(port, emu, local, ev, window)
    aligned = ev + match["best"]["offset"]
    draw_vb = submitted(emu, ev-window, aligned)
    native_draw = submitted(port, local-window, local)
    diff = scene.compare(port, emu, mode, native_draw, draw_vb)
    save(out / "structural_diff.json", diff)
    pixels = ref_compare.compare_files(scene.frame(port, local), scene.frame(emu, aligned), out)
    sound = audio(port.parent / "route.wav", emu / "audio.wav", pv, aligned)
    failed = diff["verdict"] == "FAIL" or sound["failed"] or pixels["status"] == "FAIL"
    result = dict(schema="phangrade.seeded_probe.v1", port_vblank=pv, emu_anchor=ev, emu_vblank=aligned,
                  port_draw_vblank=pv+native_draw-local, emu_draw_vblank=draw_vb, structural=diff["verdict"], pixels=pixels["status"],
                  alignment=match, audio=sound, verdict="FAIL" if failed else diff["verdict"])
    save(out / "probe.json", result)
    return result


def run(a):
    a.out.mkdir(parents=True, exist_ok=True)
    if any((a.out / name).exists() for name in ("port", "emu", "discovery", "data", "route.pad")):
        raise ValueError("use a fresh output directory")
    (a.out / "data").mkdir()
    end = timeline(a.input, a.out / "route.pad")
    if a.watch:
        a.limit = min(a.limit, end-a.window)
        pv, ev = [discover(a, side) + a.delay for side in ("port", "emu")]
    else:
        pv, ev = a.vblank, a.emu_vblank or a.vblank
    if min(pv, ev) <= a.window or max(pv, ev)+a.window > end:
        raise ValueError("capture outside input timeline")
    save(a.out / "barriers.json", dict(watch=a.watch, delay=a.delay, port=pv, emu=ev, seed=a.qa_rtc_seed,
                                      input_sha256=hashlib.sha256(a.input.read_bytes()).hexdigest()))
    for side, vb in (("port", pv), ("emu", ev)):
        cmd = command(a, side, a.out, vb-a.window, vb+a.window)
        with process(cmd, a.out, side, a.timeout):
            pass
        meta = scene.metadata(a.out / side)
        base = vb-a.window-1 if side == "port" else 0
        if (meta.get("snapshot_base_vblank", 0) != base or meta["vblanks_simulated"] != vb+a.window-base
                or meta["vblanks_captured"] != list(range(vb-a.window-base, vb+a.window-base+1))):
            raise ValueError(f"incomplete {side} window")
    return score(a.out / "port", a.out / "emu", a.out, pv, ev, a.window, a.mode)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--console", choices=("dreamcast",), default="dreamcast")
    for key in ("port", "helper", "disc", "input", "out"):
        parser.add_argument("--" + key, type=Path, required=True)
    parser.add_argument("--qa-rtc-seed", type=int, choices=[EPOCH], default=EPOCH)
    for key in ("poke", "vfs"):
        parser.add_argument("--" + key, action="append", default=[])
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--watch", "--qa-watch")
    group.add_argument("--vblank", type=int)
    parser.add_argument("--emu-vblank", type=int)
    parser.add_argument("--watch-from", type=int, default=1)
    parser.add_argument("--limit", type=int, default=10000)
    parser.add_argument("--delay", type=int, default=0)
    parser.add_argument("--window", type=int, default=3)
    parser.add_argument("--timeout", type=int, default=600)
    parser.add_argument("--mode", choices=("anchored", "drifted"), default="anchored")
    a = parser.parse_args(argv)
    if min(a.window, a.delay) < 0 or min(a.watch_from, a.timeout, a.limit) <= 0:
        parser.error("invalid bounds")
    if a.emu_vblank is not None and a.emu_vblank <= 0:
        parser.error("--emu-vblank must be positive")
    if (a.watch and a.emu_vblank is not None) or (not a.watch and a.delay):
        parser.error("use --delay with --watch or --emu-vblank with --vblank")
    for key in ("port", "helper", "disc", "input", "out"):
        setattr(a, key, getattr(a, key).resolve())
    try:
        result = run(a)
        print(result["verdict"], a.out / "probe.json")
        return {"FAIL": 1, "PASS": 0, "INCONCLUSIVE": 2}[result["verdict"]]
    except (ValueError, OSError, RuntimeError, IndexError, KeyError, TypeError, struct.error, subprocess.TimeoutExpired) as exc:
        print(exc, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
