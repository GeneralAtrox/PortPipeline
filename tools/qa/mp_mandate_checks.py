"""Reject incomplete peer evidence and evaluate the manifest's two camera modes.

Nearest existing: log_and_audio_gate.py - checks one run without paired state,
camera or save evidence.
"""
import hashlib
import re

import numpy as np
from PIL import Image

# RGB levels (0..255). Require a change in the playfield too, not just HUD text.
MIN_DELTA = 8.0
MIN_CONTRAST = 6.0
BAD_EVENT = re.compile(
    r"\b(?:resync tick|planted RAM difference|went out of step|no host function|snapshot provider failed|"
    r"fatal error|access violation|unhandled exception|segmentation fault|hash mismatch|barrier failed)\b"
    r"|\b(?:resyncs?|desyncs?|faults?|crashes)\s*[=: ]\s*[1-9]\d*\b"
    r"|\b[1-9]\d* (?:faults?|crash(?:es)?|desyncs?|resyncs?)\b(?![ =:]\s*\d)"
    r"|(?:^|\]\s*|:\s*)(?:FAULT|CRASH|DESYNC)\b(?!\s*[=: ]\s*0\b)"
    r"|\b(?:a planted desync|detected desync|desync at|process crashed)\b", re.I | re.M)


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def dc_hashes(log, seat, stop):
    hashes = re.findall(r"dc net: tick (\d+) hash ([0-9a-f]{16})\b", log)
    expected = list(range(60, stop + 1, 60))
    require([int(t) for t, _ in hashes] == expected, f"seat {seat} missing or duplicate checkpoint")
    require(all(int(h, 16) for _, h in hashes), f"seat {seat} zero hash")
    require(any(f"EXIT: --stop-at reached after {n} vertical blanks" in log for n in (stop, stop + 1)),
            f"seat {seat} stopped early")
    require(re.search(rf"dc net: seat {seat+1} tick {stop} peers 1 mask 3 matched {len(hashes)} "
                      r"rollbacks \d+ resyncs 0\b", log), f"seat {seat} incomplete peer checks")
    for tick, actual, expected_hash in re.findall(
            r"restored before tick (\d+) hash (\w+) expected (\w+)", log):
        require(tick == "1" and actual == expected_hash, f"seat {seat} checkpoint repair at {tick}")
    return hashes


def summary_hash(log, seat, console, stop):
    if console == "Saturn":
        require(f"2 seats, player {seat+1}, first tick 1," in log, f"seat {seat} incorrect slot")
        require(re.search(r"\b0 fault\(s\)", log), f"seat {seat} missing clean fault summary")
        pattern = (rf"final tick {stop} vb {stop} mask 3 RAM ([0-9a-f]{{16}}) peers 1 "
                   rf"rollbacks \d+ resyncs 0 checks {stop} end 0\b")
    elif console == "Xbox":
        require("EXIT: Xbox network run complete" in log, f"seat {seat} did not finish")
        pattern = (rf"xbox online: seat={seat} ticks={stop} hash=([0-9a-f]{{16}}) "
                   rf"checks={stop//60} resyncs=0 jitter=\d+ barrier=1\b")
    else:
        raise ValueError(f"unsupported console {console}")
    result = re.findall(pattern, log)
    require(len(result) == 1 and int(result[0], 16), f"seat {seat} incomplete checks or failed barrier")
    return result[0]


def lockstep(driver, logs, codes, seats):
    require(codes == [0, 0], f"seat exit codes {codes}")
    require(len(logs) == 2, "missing seat log")
    console, stop = driver.route.console, driver.route.stop
    for seat, log in enumerate(logs):
        console_log = seats[seat] / "stdout.log"
        event = BAD_EVENT.search(log)
        if not event and console_log.is_file():
            event = BAD_EVENT.search(console_log.read_text(errors="replace"))
        if event:
            raise ValueError(f"seat {seat} reported {event[0].strip()}")
        if driver.game == "deathrow":
            require(f"deathrow: fullscreen local view seat={seat}" in log, f"seat {seat} missing local view")
        if driver.game == "mechassault":
            require("Campaign co-op: Mission01.wdf P1=" in log, f"seat {seat} missed co-op mission")
    if console == "Dreamcast":
        a, b = (dc_hashes(log, i, stop) for i, log in enumerate(logs))
        for (tick, left), (_, right) in zip(a, b):
            require(left == right, f"state mismatch at tick {tick}")
        return dict(hashes=len(a), parity_pct=100, final_hash=a[-1][1], source="paired tick logs")
    a, b = (summary_hash(log, i, console, stop) for i, log in enumerate(logs))
    require(a == b, "final RAM hashes differ")
    if console == "Saturn":
        ram = [seat / f"ram_{stop:06}.bin" for seat in seats]
        require(all(p.stat().st_size for p in ram) and ram[0].read_bytes() == ram[1].read_bytes(),
                "final RAM dumps differ or are empty")
    return dict(hashes=stop if console == "Saturn" else stop // 60, parity_pct=100,
                final_hash=a, source="peer check counts and final barrier")


def divider(frame):
    """Look near the midpoint for solid separator lines between textured regions."""
    for axis, pixels in (("horizontal", frame), ("vertical", frame.transpose(1, 0, 2))):
        n = len(pixels)
        for i in range(n // 2 - n // 20, n // 2 + n // 20 + 1):
            row = pixels[i]
            colour = np.median(row, axis=0)
            if (np.abs(row - colour).max(axis=1) <= 5).mean() < .90:
                continue
            width = n // 24
            sides = (pixels[i-width:i], pixels[i+1:i+1+width])
            if all(np.abs(side - colour).mean() > 12 for side in sides):
                return f"{axis} divider at {i}"
    return None


def visual(mode, paths, size):
    require(len(paths) == 2, "missing seat frame")
    frames = []
    for seat, path in enumerate(paths):
        with Image.open(path) as image:
            require(image.format == "PNG" and image.size == size,
                    f"seat {seat} expected {size} PNG, got {image.size} {image.format}")
            frame = np.asarray(image.convert("RGB"), dtype=np.float32)
        require(frame.std(axis=(0, 1)).mean() > MIN_CONTRAST, f"seat {seat} blank frame")
        if mode == "own_screen":
            seam = divider(frame)
            require(not seam, f"seat {seat} {seam}")
            h, w = frame.shape[:2]
            for half in (frame[:h//2], frame[h//2:], frame[:, :w//2], frame[:, w//2:]):
                require(half.std(axis=(0, 1)).mean() > MIN_CONTRAST, f"seat {seat} empty half-frame")
        frames.append(frame)
    diff = np.abs(frames[0] - frames[1])
    delta = float(diff.mean())
    if mode == "own_screen":
        center = diff[h//4:3*h//4, w//4:3*w//4].mean()
        require(min(delta, center) > MIN_DELTA,
                f"insufficient camera difference, mean {delta:.2f}, center {center:.2f} (need > {MIN_DELTA})")
    elif mode == "couch_coop":
        require(not diff.any(), f"shared frames differ, mean RGB delta {delta:.4f}")
    else:
        raise ValueError(f"unknown camera mode {mode}")
    return dict(mean_delta=round(delta, 4), resolution="%dx%d" % size)


def save_rules(title):
    return [key for key, value in title.items() if value and ("save" in key or "keep_quest" in key)]


def save_gate(title, paths):
    if not save_rules(title):
        return dict(status="N/A", reason="no title save rule")
    if paths is None:
        return dict(status="N/A", reason="route exports no save")
    require(len(paths) == 2, "expected two save paths")
    sizes = []
    for seat, path in enumerate(paths):
        require(path is not None and path.is_file(), f"seat {seat} missing save")
        data = path.read_bytes()
        require(data and any(data) and data.count(255) != len(data), f"seat {seat} empty or erased save")
        sizes.append(len(data))
    require(not paths[0].samefile(paths[1]), "both seats reference the same file")
    return dict(paths=list(map(str, paths)), bytes=sizes,
                sha256=[hashlib.sha256(p.read_bytes()).hexdigest() for p in paths])
