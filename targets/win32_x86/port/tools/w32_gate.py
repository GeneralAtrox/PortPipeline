"""Require ordered startup, media reads and identical first visible frames in two bounded headless runs.
Nearest existing: gen_win32_x86.py - its single run has no media or repeatability assertions.
"""
import argparse
from collections import deque
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile


def evidence(lines, markers, resource, m2=None, *, require_audio=True):
    frames, calls, tail = [], [], deque(maxlen=16)
    opened = read = seek = False
    pcm = None
    history = []
    resource = resource.casefold()
    for raw in lines:
        line = raw.rstrip()
        tail.append(line)
        if "W32 fault" in line:
            raise ValueError(line)
        if line.startswith("call "):
            calls.append(int(line.split()[1], 16))
        if line.startswith("opened media "):
            name = line[13:].rsplit(" id=", 1)[0]
            opened |= Path(name.replace("\\", "/")).name.casefold() == resource
        if opened and line.startswith(("read ", "seek ")):
            op, rest = line.split(" ", 1)
            name, n = rest.rsplit(" ", 1)
            if Path(name.replace("\\", "/")).name.casefold() == resource:
                read |= op == "read" and int(n) > 0
                seek |= op == "seek"
        if line.startswith("frame="):
            frame = dict(p.split("=", 1) for p in line.split())
            if frame["nonblank"] == "1" and not (opened and read and seek):
                raise ValueError("nonblank frame before media evidence")
            frames.append(frame)
        if line.startswith(("preview cancelled ", "rewind committed ")):
            history.append(dict(p.split("=", 1) for p in line.split()[2:]))
        if line.startswith("pcm="):
            pcm = line[4:]
    positions = [calls.index(m) if m in calls else -1 for m in markers]
    if -1 in positions or positions != sorted(positions):
        raise ValueError(f"missing or unordered startup markers {positions}")
    visible = next((f for f in frames if f["nonblank"] == "1"), None)
    if m2:
        start, target, stop = m2
        ids = [*range(1, start+1), *range(target+1, stop+1)]
        if [int(f["frame"]) for f in frames] != ids or frames[target:start] != frames[start:2*start-target]:
            raise ValueError("missing or divergent replay frames")
        if [int(row["frame"]) for row in history] != [start, target]:
            raise ValueError("missing cancel/commit")
        for row in history:
            frame = frames[int(row["frame"])-1]
            if any(row[key] != frame[key] for key in ("xrgb", "audio")):
                raise ValueError("restore hash mismatch")
        if require_audio:
            if int(frames[-1]["samples"]) <= int(frames[target-1]["samples"]) or frames[-1]["audio"] != pcm:
                raise ValueError("PCM did not advance or hash changed")
        elif pcm != "811c9dc5" or any(f["samples"] != "0" or f["audio"] != pcm for f in frames):
            raise ValueError("unexpected PCM without the audio pack")
    if not pcm or not visible or not all(
            re.fullmatch("[0-9a-f]{8}", visible[k]) for k in ("index", "palette", "xrgb")):
        raise ValueError("missing first frame or audio hash\n" + "\n".join(tail))
    return dict(markers=[f"{m:08x}" for m in markers], media=resource, first=visible, pcm=pcm, history=history,
                trace_sha256=hashlib.sha256(json.dumps(frames, sort_keys=True).encode()).hexdigest())


def check(out, media, markers, resource, seconds, m2=None, script=None, guest_args=""):
    if m2 and not 0 < m2[1] < m2[0] < m2[2]:
        raise ValueError("require 0 < target < start < stop")
    # Older bundles lack pack metadata. Keep their original audio proof.
    require_audio = True
    manifest = out/"port.json"
    if manifest.is_file():
        info = json.loads(manifest.read_text(encoding="utf-8"))
        if "packs" in info:
            from w32_build import select_packs
            require_audio = "audio" in select_packs(info["imports"], info["packs"])
    results = []
    for _ in range(2):
        with tempfile.TemporaryDirectory(dir=out) as scratch, tempfile.TemporaryFile(dir=out) as log:
            cmd = [out/"w32_run.exe", "--headless", "--trace", "--addons", "off",
                   "--budget-ms", "120000", "--media", media, "--image", out/"workspace/image.bin",
                   "--save", Path(scratch)/"saves"]
            if m2:
                cmd.extend(["--history-test", f"{m2[0]},{m2[1]}", "--stop-frame", str(m2[2])])
            else:
                cmd.append("--first-frame")
            if guest_args:
                cmd.extend(["--guest-args", guest_args])
            if script:
                cmd.extend(["--input", script])
            run = subprocess.run(cmd, cwd=scratch, stdout=subprocess.DEVNULL, stderr=log, timeout=seconds)
            log.seek(0)
            lines = (line.decode(errors="replace") for line in log)
            if run.returncode:
                raise RuntimeError(f"port returned {run.returncode}\n" + "".join(deque(lines, maxlen=20)))
            results.append(evidence(lines, markers, resource, m2, require_audio=require_audio))
    if results[0] != results[1]:
        raise ValueError(f"non-repeatable output {results}")
    return dict(runs=2, **results[0])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    parser.add_argument("media", type=Path)
    parser.add_argument("--resource", required=True)
    parser.add_argument("--markers", type=lambda s: int(s, 16), nargs="+", required=True)
    parser.add_argument("--seconds", type=int, default=120)
    parser.add_argument("--m2", type=int, nargs=3, metavar=("START", "TARGET", "STOP"))
    parser.add_argument("--input")
    parser.add_argument("--guest-args", default="")
    args = parser.parse_args()
    result = check(args.out.resolve(), args.media.resolve(), args.markers, args.resource, args.seconds, args.m2, args.input, args.guest_args)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
