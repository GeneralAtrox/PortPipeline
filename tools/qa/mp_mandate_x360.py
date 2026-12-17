"""Too Human Mode B timing, HUD checks and proof images.

Nearest existing: mp_mandate_checks.py - lockstep titles have neither XSession
world transitions nor Too Human's separate output-mix counters.
"""
import csv
import re

import numpy as np
from PIL import Image, ImageDraw, ImageFont

if __package__:
    from .mp_mandate_checks import require
else:
    from mp_mandate_checks import require


def start_press(host_log):
    # The fall is timed in seconds. Use the preceding run's measured onset
    # to place a single START press inside the active descent on this machine.
    onset = re.search(r"TH: Valkyrie step 1 id \w+ frame (\d+)", host_log)
    return min(int(onset[1])+150, 6550) if onset else 6300


def metrics(log, trace):
    args = (trace.parent / "args.txt").read_text()
    require("--fixed-clock 0" in args and "--game-speed 100" in args, "no real-clock evidence")
    gaps = re.findall(r"sound: (\d+) device gaps", log)
    mixed = re.findall(r"sound: (\d+) frames of the game's own mix .*?went to the output, (\d+) underruns", log)
    peak = re.search(r"sound: stereo PCM peak ([\d.]+)", log)
    require(len(gaps) == len(mixed) == 1 and int(mixed[0][0]) and peak and float(peak[1]) > 0,
            "missing active mix or output counters")
    load = re.search(r"loading start \(world01\.zzz\.gz\).*?vertical blank (\d+)", log)
    require(load, "missing campaign load")
    end = re.search(rf"loading end .*?vertical blank (\d+): .*?from vertical blank {load[1]}\b", log)
    require(end, "campaign load did not finish")
    with trace.open(newline="") as stream:
        frames = list(csv.DictReader(stream))
    require(frames and {"vblank", "t_us", "gap_us"} <= frames[0].keys(), "invalid frame trace")
    stop = re.search(r"EXIT: --stop-at reached after (\d+)", log)
    require(stop and int(frames[-1]["vblank"]) >= int(stop[1])-1, "truncated trace")
    # Include all later scene changes, even the Valkyrie and the final partial D3D window.
    play = [r for r in frames if int(r["vblank"]) > int(end[1])]
    require(len(play) > 300, "short campaign trace")
    span = int(play[-1]["t_us"]) - int(play[0]["t_us"])
    require(span > 0, "invalid play timestamps")
    gaps_ms = [int(r["gap_us"]) / 1000 for r in play]
    shown = re.search(r"play summary: shown_fps ([\d.]+)", log)
    require(shown, "missing whole-run FPS")
    return dict(fps=round((len(play)-1)*1e6/span, 3), whole_run_fps=float(shown[1]),
                gameplay_from=int(end[1])+1, gameplay_frames=len(play),
                max_gameplay_freeze_ms=max(gaps_ms), freezes_over_250=sum(t > 250 for t in gaps_ms),
                max_all_ms=max(int(r["gap_us"]) for r in frames)/1000,
                audio_gaps=int(gaps[0]), audio_underruns=int(mixed[0][1]), mixed_frames=int(mixed[0][0]))


def hud(paths):
    """Require one green teammate health bar in the 720p top-left HUD slot."""
    for i, path in enumerate(paths):
        with Image.open(path) as image:
            r, g, b = np.asarray(image.convert("RGB"), dtype=int).transpose(2, 0, 1)
        green = (g > 135) & (g > r + 25) & (g > b + 65)
        for x, y in ((0, 0), (640, 0), (0, 360), (640, 360)):
            bar = green[y+20:y+95, x+30:x+300].sum(axis=1).max() >= 75
            require(bool(bar) == (x == y == 0), f"seat {i} missing or repeated teammate HUD")
    return "one teammate bar per view"


def report(row):
    gates = row["gates"]
    doc = ["## Too Human · Xbox 360 Mode B", "",
           "The two peers use the in-game Online menu and local room discovery. "
           "Each run uses separate campaign save copies, a real clock and 5% simulated packet loss. "
           "XSession and np_chan provide connection and reliable queue evidence. "
           "Lockstep hash parity does not apply.", "",
           "| Input | Session | Seat | Sent | Injected losses | Retries | Bad | Dropped | FPS in campaign | Whole run | Gaps | Underruns | Max ms | Over 250 ms |",
           "|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|"]
    notes = []
    for prefix, label, key, sub in (("", "Guest A", "guest_skip", ""),
                                    ("start_", "Host START", "host_skip", "host-start/")):
        session = gates.get(prefix+"session", {})
        if not session:
            continue
        perf = gates.get(prefix+"perf", {}).get("seats", [])
        for i, seat in enumerate(("Host", "Guest")):
            stats = session.get("traffic", [{}, {}])[i]
            data = {**stats, **((perf[i] if perf else None) or {})}
            keys = ("sent", "planted", "retransmits", "bad", "dropped", "fps", "whole_run_fps",
                    "audio_gaps", "audio_underruns", "max_gameplay_freeze_ms", "freezes_over_250")
            path = f"{row['evidence']}/{sub}seat{i}"
            doc.append(f"| {label} | {session.get('session', 'unverified')} | [{seat}]({path}/run.log) | "
                       + " | ".join(str(data.get(k, "—")) for k in keys) + " |")
        skip = gates.get(key, {})
        if "host_ms" in skip:
            remote = f", guest request to replicated exit {skip['guest_ms']} ms" if "guest_ms" in skip else ""
            notes.append(f"- {label} reached host death exit in {skip['host_ms']} ms{remote}.")
        if session.get("status") == "PASS":
            notes.append(f"- {label} connected both profiles and closed without an unacknowledged-message warning.")
    return [*doc, "", *notes, "", "Campaign timing starts at the end of the first Hall of Heroes load "
            "and includes subsequent scene changes. Whole-run FPS includes boot. "
            "Audio uses the SDL dummy device. Each HUD check looks for one teammate health bar.", ""]


def descent(folder, pattern, label):
    log = folder / "seat0/run.log"
    if not log.exists():
        return []
    skip = re.search(pattern, log.read_text(errors="replace"))
    if not skip:
        return []
    at = int(skip[1])
    shots = [int(p.stem[6:]) for p in log.parent.glob("frame_*.png")]
    before = max((f for f in shots if f < at), default=0)
    after = min((f for f in shots if f > at+20), default=0)
    return [(0, before, "Valkyrie", folder), (0, after, f"After {label}", folder)]


def proof(row, folder):
    tiles = [(0, 1690, "Host Game", folder), (1, 1870, "Open Rooms", folder),
             (0, 3400, "Host lobby", folder), (1, 3400, "Player lobby", folder),
             (0, 4400, "Hall of Heroes", folder), (1, 4400, "Hall of Heroes", folder),
             (0, row["frame"], "Host camera", folder), (1, row["frame"], "Guest camera", folder)]
    tiles += descent(folder, r"TH: guest skip scene \d+ frame (\d+)", "guest A")
    tiles += descent(folder / "host-start", r"TH: skip 0010 .*? frame (\d+)", "host START")
    image = Image.new("RGB", (1104, 58 + 348*(len(tiles)//2)), "#0b141f")
    draw = ImageDraw.Draw(image)
    font = ImageFont.load_default(size=17)
    draw.text((16, 12), f"TOO HUMAN    /    Xbox 360    /    5% loss    /    {row['status']}",
              font=ImageFont.load_default(size=22), fill="#f5d8a1")
    for i, (seat, number, label, source) in enumerate(tiles):
        x, y = 16 + 544*(i % 2), 54 + 348*(i // 2)
        draw.text((x, y), f"{label}   /   Seat {seat}   /   {number}", font=font, fill="#bbd5ef")
        try:
            with Image.open(source / f"seat{seat}/frame_{number:06d}.png") as frame:
                image.paste(frame.convert("RGB").resize((528, 297), Image.Resampling.LANCZOS), (x, y+28))
        except OSError:
            draw.text((x+80, y+145), "Capture unavailable", font=font, fill="#ff998c")
    image.save(folder / "proof.png")
    image.save(folder.parent / "proof.png")
    return image
