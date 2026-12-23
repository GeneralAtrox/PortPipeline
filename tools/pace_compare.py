"""The pace check's compare: does the camera turn (and the player walk) at the same pace at two tick rates?

Reads two recordings made with the kit's --pace-record (port/base/pace_rec.c; one CSV row per tick: tick, vertical
blank, the machine's clock, the --pace-watch game words, the main 3D scene's recovered view direction f and eye e).
The standard test, the owner's protocol: from the same starting state, hold the same constant input for exactly one
second (30 ticks at 30 Hz, 60 at 60 Hz), take the camera at the start and at the end, and report the angle turned in
that second at each rate and the difference in degrees and percent. Each hold is measured twice: the second from rest
(from the press) and a settled second (1.5 s to 2.5 s into the hold, once any ramp-up is over). "One second" is the
tick count; the game's own clock (--clock, a watched column) and the machine's clock are reported beside it, and a
disagreement between them is itself a finding. Every tick of the slower run is matched against the faster run at the
same time since the press, so the faster run can be shown to pass through the same angles.

Axes: yaw and pitch of f about the world's up axis (the component of f that varies least over the holds), and the
eye's horizontal speed for a walk. Pass rule (proposed): the one-second angle agrees within max(0.5 deg, 2 %), and no
matched tick differs by more than the angle the turn covers in one slow tick plus 0.5 deg (a press reaches the game one
tick after it is made, so one slow tick of lag is inherent in the input path, not in the game's pacing).

usage: pace_compare.py --a turn30.csv:30 --b turn60.csv:60 --hold NAME:START_S:DUR_S:AXIS [...] [--clock COLUMN]
       [--out DIR]   AXIS: yaw | pitch | walk; START_S is the press time in console seconds (tick = START_S * rate).
Writes DIR/pace.md (the table), DIR/pace.json and DIR/pace.svg (angle against time since the press).

Nearest existing: tools/qa (frame and scene diffs of pictures) - it compares what is drawn, not the camera's
transform against time; play_stats/tick-cost report frame times, not the game's state. No tool reads pace_rec's CSV.
"""
from __future__ import annotations

import argparse
import csv
import json
import math
import os
import sys


def load(path: str) -> dict[int, dict[str, float]]:
    rows: dict[int, dict[str, float]] = {}
    with open(path, newline="") as f:
        lines = [ln for ln in f if not ln.startswith("#")]
    for r in csv.DictReader(lines):
        try:
            rows[int(r["tick"])] = {k: float(v) for k, v in r.items() if v not in ("", None)}
        except ValueError:
            continue
    return rows


MAX_EYE_STEP = 100.0  # world units one tick may move the eye; MechAssault walks about 1 per 30 Hz tick
MAX_TURN_STEP = 30.0  # degrees one tick may turn the camera; MechAssault's fastest turn is about 5 per 30 Hz tick


def candidates(r: dict[str, float] | None):
    """the tick's camera candidates (samples, f, e): the main group and the recorder's alternates"""
    if not r:
        return []
    out = []
    for pre, n in [("", "group_verts")] + [(f"a{g}_", f"a{g}_n") for g in range(1, 16)]:
        if r.get(n, 0) > 0:
            f = tuple(r[pre + k] for k in ("fx", "fy", "fz"))
            e = tuple(r[pre + k] for k in ("ex", "ey", "ez"))
            if all(math.isfinite(v) for v in f + e):
                out.append((r[n], f, e))
    return out


def track(rows, t0, n):
    """the world camera over ticks t0..t0+n: from each candidate at t0, follow the nearest eye tick to tick; the track
    that carries the most samples wins (static world geometry is the bulk of a scene and moves continuously)"""
    best, best_score = None, -1.0
    for seed in candidates(rows.get(t0)):
        cur, path, score, gap = seed, [], 0.0, 1
        for t in range(t0, t0 + n + 1):
            cs = candidates(rows.get(t))
            if not cs:
                path.append(None)
                gap += 1
                continue
            c = min(cs, key=lambda c: math.dist(c[2], cur[2]) + 50.0 * math.dist(c[1], cur[1]))
            turn = math.degrees(math.acos(max(-1.0, min(1.0, sum(x * y for x, y in zip(c[1], cur[1]))))))
            if math.dist(c[2], cur[2]) > MAX_EYE_STEP * gap or turn > MAX_TURN_STEP * gap:  # another object's copy
                path.append(None)
                gap += 1
                continue
            cur, gap = c, 1
            path.append(c)
            score += c[0]
        if score > best_score:
            best, best_score = path, score
    return best or [None] * (n + 1)


def up_axis(runs, holds) -> int:
    """the component of f that varies least over every hold (the camera turns about it)"""
    var = [0.0, 0.0, 0.0]
    for rows, rate in runs:
        for h in holds:
            path = [c for c in track(rows, round(h["start"] * rate), round(h["dur"] * rate)) if c]
            for k in range(3):
                xs = [c[1][k] for c in path]
                if len(xs) > 1:
                    m = sum(xs) / len(xs)
                    var[k] += sum((x - m) ** 2 for x in xs) / len(xs)
    return min(range(3), key=lambda k: var[k])


def series(rows, rate, start_tick, n_ticks, axis, up):
    """value per tick from start_tick (degrees for yaw/pitch, world units walked for walk), unwrapped"""
    a, b = [k for k in range(3) if k != up]
    path = track(rows, start_tick, n_ticks)
    out, prev, off = [], None, 0.0
    for c in path:
        if not c:
            out.append(math.nan)
            continue
        f, e = c[1], c[2]
        if axis == "walk":
            out.append((e[a], e[b]))
            continue
        if axis == "pitch":
            out.append(math.degrees(math.asin(max(-1.0, min(1.0, f[up])))))
            continue
        y = math.degrees(math.atan2(f[b], f[a]))
        if prev is not None:
            while y + off - prev > 180:
                off -= 360
            while y + off - prev < -180:
                off += 360
        prev = y + off
        out.append(prev)
    if axis == "walk":  # distance walked since the window's start
        o, base = [], next((p for p in out if isinstance(p, tuple)), None)
        for p in out:
            o.append(math.hypot(p[0] - base[0], p[1] - base[1]) if isinstance(p, tuple) and base else math.nan)
        return o
    base = next((v for v in out if math.isfinite(v)), math.nan)
    return [v - base for v in out]


def second(rows, rate, tick0, clock):
    """the clocks over one second of ticks: game clock delta and machine clock delta, seconds"""
    r0, r1 = rows.get(tick0), rows.get(tick0 + rate)
    if not r0 or not r1:
        return math.nan, math.nan
    g = r1.get(clock, math.nan) - r0.get(clock, math.nan) if clock else math.nan
    return g, (r1["clock_ms"] - r0["clock_ms"]) / 1000.0


def measure(runs, h, up, clock):
    res = {"name": h["name"], "axis": h["axis"], "windows": []}
    kinds = [("from rest", 0.0)] + ([("settled", 1.5)] if h["dur"] >= 2.5 else [])
    for label, lead in kinds:
        w = {"window": label, "runs": []}
        per = []
        for rows, rate in runs:
            t0 = round((h["start"] + lead) * rate)
            s = series(rows, rate, t0, rate, h["axis"], up)
            g, m = second(rows, rate, t0, clock)
            per.append((s, rate))
            steps = sorted(s[i + 1] - s[i] for i in range(len(s) - 1) if math.isfinite(s[i]) and math.isfinite(s[i + 1]))
            value, how = s[-1], "ends"
            if (len(s) - 1 - len(steps)) * 10 > rate and len(steps) >= rate // 3:  # over a tenth of the ticks lack a camera
                value, how = sum(steps) / len(steps) * rate, f"mean step x {rate}"
            w["runs"].append({"rate": rate, "tick0": t0, "ticks": rate, "value": value, "how": how, "game_s": g,
                              "clock_s": m, "missing": sum(1 for v in s if not math.isfinite(v)), "steps": len(steps)})
        (sa, ra), (sb, rb) = per
        va, vb = w["runs"][0]["value"], w["runs"][1]["value"]
        w["diff"] = vb - va
        w["diff_pct"] = 100.0 * (vb - va) / va if va else math.nan
        k = rb // ra if ra and rb % ra == 0 else 0
        deltas = [sb[i * k] - sa[i] for i in range(len(sa)) if k and i * k < len(sb)
                  and math.isfinite(sa[i]) and math.isfinite(sb[i * k])]
        w["matched_ticks"] = len(deltas)
        w["max_tick_diff"] = max((abs(d) for d in deltas), default=math.nan)
        slow_tick = abs(va) / ra if ra else math.nan
        w["tolerance_s"] = max(0.5, 0.02 * abs(va)) if h["axis"] != "walk" else max(0.02 * abs(va), 1e-3)
        w["tolerance_tick"] = slow_tick + (0.5 if h["axis"] != "walk" else 0.02 * abs(va))
        w["pass"] = abs(w["diff"]) <= w["tolerance_s"] and (w["max_tick_diff"] <= w["tolerance_tick"])
        w["series"] = {str(r): s for s, r in per}
        res["windows"].append(w)
    return res


def fmt(v, unit=""):
    return "-" if not isinstance(v, (int, float)) or not math.isfinite(v) else f"{v:.2f}{unit}"


def table(results, names) -> str:
    a, b = names
    lines = [f"| Test (1.000 s) | {a} Hz | {b} Hz | Difference | Difference % | Game clock {a}/{b} (s) |"
             f" Machine clock {a}/{b} (s) | Worst matched tick | Ticks without camera {a}/{b} | Pass |",
             "|---|---|---|---|---|---|---|---|---|---|"]
    for r in results:
        unit = " u" if r["axis"] == "walk" else " deg"
        for w in r["windows"]:
            ra, rb = w["runs"]
            lines.append(f"| {r['name']} ({r['axis']}, {w['window']}) | {fmt(ra['value'], unit)} | {fmt(rb['value'], unit)}"
                         f" | {fmt(w['diff'], unit)} | {fmt(w['diff_pct'], ' %')} | {fmt(ra['game_s'])} / {fmt(rb['game_s'])}"
                         f" | {fmt(ra['clock_s'])} / {fmt(rb['clock_s'])} | {fmt(w['max_tick_diff'], unit)}"
                         f" | {ra['missing']} / {rb['missing']}{' (mean step)' if 'mean' in ra['how'] + rb['how'] else ''}"
                         f" | {'yes' if w['pass'] else 'NO'} |")
    return "\n".join(lines) + "\n"


def svg(results, names) -> str:
    plots = [(r, w) for r in results for w in r["windows"]]
    W, H, pad = 360, 200, 30
    cols = 2
    rows_n = (len(plots) + cols - 1) // cols
    out = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{W * cols}" height="{H * rows_n}" font-family="sans-serif"'
           f' font-size="11">', '<rect width="100%" height="100%" fill="white"/>']
    colours = ("#1f77b4", "#d62728")
    for i, (r, w) in enumerate(plots):
        ox, oy = (i % cols) * W, (i // cols) * H
        ss = [(w["series"][str(run["rate"])], run["rate"]) for run in w["runs"]]
        vals = [v for s, _ in ss for v in s if math.isfinite(v)] or [0.0]
        lo, hi = min(vals + [0.0]), max(vals + [0.0])
        hi = hi if hi > lo else lo + 1
        out.append(f'<text x="{ox + pad}" y="{oy + 14}">{r["name"]} ({r["axis"]}, {w["window"]})</text>')
        out.append(f'<rect x="{ox + pad}" y="{oy + 20}" width="{W - 2 * pad}" height="{H - 50}" fill="none" stroke="#999"/>')
        for (s, rate), c in zip(ss, colours):
            pts = [f"{ox + pad + (W - 2 * pad) * j / (len(s) - 1):.1f},{oy + 20 + (H - 50) * (hi - v) / (hi - lo):.1f}"
                   for j, v in enumerate(s) if math.isfinite(v)]
            out.append(f'<polyline fill="none" stroke="{c}" stroke-width="1.5" points="{" ".join(pts)}"/>')
            out.append(f'<text x="{ox + pad + (60 if rate != names[0] else 0)}" y="{oy + H - 14}" fill="{c}">{rate} Hz</text>')
        out.append(f'<text x="{ox + W - pad - 70}" y="{oy + H - 14}">0 to 1 s; {fmt(lo)} to {fmt(hi)}</text>')
    out.append("</svg>")
    return "\n".join(out)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--a", required=True, help="FILE:RATE, the slower (original) run")
    ap.add_argument("--b", required=True, help="FILE:RATE, the run at the new tick rate")
    ap.add_argument("--hold", action="append", required=True, help="NAME:START_S:DUR_S:AXIS (yaw, pitch or walk)")
    ap.add_argument("--clock", default="", help="the watched column holding the game's own clock in seconds")
    ap.add_argument("--out", default=".")
    o = ap.parse_args()
    runs = []
    for spec in (o.a, o.b):
        path, rate = spec.rsplit(":", 1)
        runs.append((load(path), int(rate)))
    holds = []
    for spec in o.hold:
        name, start, dur, axis = spec.split(":")
        holds.append({"name": name, "start": float(start), "dur": float(dur), "axis": axis})
    assert all(h["axis"] in ("yaw", "pitch", "walk") for h in holds), "AXIS is yaw, pitch or walk"
    clock = o.clock if o.clock else ""
    up = up_axis(runs, [h for h in holds if h["axis"] != "walk"] or holds)
    results = [measure(runs, h, up, clock) for h in holds]
    names = (runs[0][1], runs[1][1])
    os.makedirs(o.out, exist_ok=True)
    md = table(results, names)
    with open(os.path.join(o.out, "pace.md"), "w") as f:
        f.write(md)
    with open(os.path.join(o.out, "pace.json"), "w") as f:
        json.dump({"up_axis": "xyz"[up], "clock": clock, "results": results}, f, indent=1, default=str)
    with open(os.path.join(o.out, "pace.svg"), "w") as f:
        f.write(svg(results, names))
    sys.stdout.write(md)
    return 0 if all(w["pass"] for r in results for w in r["windows"]) else 1


if __name__ == "__main__":
    sys.exit(main())
