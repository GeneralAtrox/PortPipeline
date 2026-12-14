"""Verify an Xbox --rewind-test run including both branches and captured audio.

Nearest existing: xbp_gpu_oracle replays individual draw packs. This checks
the original, rewound and re-executed game, recording and PCM together.
"""
import argparse
import hashlib
import re
import statistics
from pathlib import Path


def require(condition, message):
    if not condition:
        raise SystemExit(message)


def check(log, pcm, seconds=5):
    text = log.read_text(encoding="utf-8", errors="replace")
    require("EXIT: rewind test complete" in text and "STOP " not in text, "run did not finish cleanly")
    times = []
    print("frame   guest_ms  dirty_pages  dirty_MiB  changed_pages  state_bytes  capture_ms")
    for match in re.finditer(r"rewind: frame=(\d+) ms=(\d+) dirty=(\d+) MiB=\S+ changed=(\d+) state=(\d+) capture_ms=(\S+)", text):
        frame, ms, pages, changed, state, duration = match.groups()
        print(f"{frame:>5} {ms:>10} {pages:>12} {int(pages)/256:>10.6f} {changed:>14} {state:>12} {duration:>11}")
        times.append((int(frame), int(ms), int(pages), float(duration)))
    lead = 5 if seconds == 5 else 0
    count = lead + 1 + 3 * seconds
    require(len(times) >= count, "missing checkpoints")
    times = times[-count:]
    end = lead + seconds
    require(times[end][1] - times[0][1] >= end * 1000, "initial run too short")
    elapsed = times[end][1] - times[lead][1]
    require(seconds * 1000 <= elapsed < seconds * 1050, "interval outside VBlank rounding")
    for start in (end + 1, end + seconds + 1):
        require([t[:2] for t in times[lead+1:end+1]] == [t[:2] for t in times[start:start+seconds]], "clock or frame drift")
    latency = [t[3] for t in times[1:]]
    print(f"Incremental median {statistics.median(latency):.3f} ms, max {max(latency):.3f} ms")
    marks = {label: (int(frame), int(n)) for label, frame, n in
             re.findall(r"rewind: (\w+) frame=(\d+) sha256=\w+ pcm_frames=(\d+)", text)}
    require(len(re.findall(r"rewind: restored \d+ ->", text)) == 2, "expected two restores")
    for labels, expected in [(("before", "restored", "second"), times[lead][0]),
                             (("origin", "forward", "resumed"), times[end][0])]:
        for suffix in ("png", "ptrec"):
            hashes = set()
            for label in labels:
                require(marks[label][0] == expected, f"{label} frame mismatch")
                path = log.parent / "shots" / f"{label}_{expected:04d}.{suffix}"
                require(path.stat().st_size > 16, f"empty {path}")
                hashes.add(hashlib.sha256(path.read_bytes()).hexdigest())
            require(len(hashes) == 1, f"{suffix} mismatch for {labels}")
            print(f"{expected} {suffix} identical {hashes.pop()}")
    if pcm:
        segments = []
        with pcm.open("rb") as stream:
            for a, b in (("before", "origin"), ("restored", "forward"), ("second", "resumed")):
                stream.seek(4 * marks[a][1])
                size = 4 * (marks[b][1] - marks[a][1])
                block = stream.read(size)
                require(size > 0 and len(block) == size and any(block), "missing or silent PCM segment")
                segments.append(hashlib.sha256(block).hexdigest())
        require(len(set(segments)) == 1, "PCM mismatch")
        print(f"{size//4} stereo PCM frames identical {segments[0]}")
    print("PASS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--pcm", type=Path)
    parser.add_argument("--seconds", type=int, choices=(5, 60), default=5)
    args = parser.parse_args()
    check(args.log, args.pcm, args.seconds)
