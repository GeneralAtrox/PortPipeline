"""The widescreen check's cull detector (kind=cull-4:3, report-only): reads objects.bin (base/wide_check_cull.c).

A game widened by the kit still runs its own visibility test against the old 4:3 view, so an object whose box lies in a
side strip is never submitted, and the renderer never sees it. Two ways to find that, both console-agnostic (they use
only each draw's identity hash, screen box, depth range and vertex count, and where the 4:3 edge lies):

  scan RUN      one run. Objects are followed frame to frame (same identity, nearest box), so an "appear" is a new
                object, not an animation frame or a reordered draw. Frames where most objects change at once (camera
                cuts, scene loads) and the frames around them are dropped, as are flickers shorter than MIN_LIFE frames
                and boxes that fill the screen. What is left: each object's first and last box. A game that culls
                against 4:3 makes moving objects appear (moving inward) and vanish (moving outward) with the whole box
                inside a side strip; a game that culls against the frame makes them appear and vanish at the frame's
                edge. score = strip / (strip + edge) over moving events.
  oracle OFF ON two runs of one replay, the second with the game's cull widened (game.json wide_cull or a wrap such as
                Power Stone 2's Wide_ModelIsVisible; base/present_wide.c, --wide-check-cull-off keeps 4:3). Any object
                drawn in ON and missing in OFF in the same frame, with its box wholly in a side strip, was culled
                against 4:3. Draws missing inside the 4:3 view measure how far the runs drifted apart.
  hist RUN... PNG  the inner-edge histogram of the scan's events, one row per run.

Lines go to RUN/wide_check_cull.txt in the other wide checks' format; nothing fails a gate (report-only).
Nearest existing: wide_check.py (the gate and the seam check on screenshots; per-frame only, no history)."""
import argparse
import json
import sys
from pathlib import Path

import numpy as np

REC = np.dtype([("frame", "<u4"), ("verts", "<u4"), ("id", "<u8"), ("x0", "<f4"), ("y0", "<f4"), ("x1", "<f4"),
                ("y1", "<f4"), ("z0", "<f4"), ("z1", "<f4"), ("order", "<u4"), ("vblank", "<u4")])
GONE = 3          # frames an object may be missing and still be the same object
MIN_LIFE = 4      # a track shorter than this is a flicker, not an object
CUT_SHARE = 0.4   # a frame where this share of objects appear or vanish is a cut
CUT_GUARD = 4     # frames dropped either side of a cut
TOL = 0.015       # slack at the 4:3 edge and the frame edge, in frame half-widths
MOVE = 0.004      # least sideways speed (half-widths a frame) for an event to count as moving
THRESHOLD = 0.4   # scan score that is a finding: negatives measured <= 0.18, the positive 0.66 (REPORT_CULL.md)
MIN_EVENTS = 12   # fewer moving strip+edge events than this: no verdict


def edge_of(run, given=None):
    """The 4:3 edge in frame half-widths: given, else objects.json's (the engine writes it), else 16:9's 0.75."""
    if given:
        return given
    meta = Path(run) / "objects.json"
    return float(json.loads(meta.read_text(encoding="utf-8"))["edge"]) if meta.is_file() else 0.75


def load(run):
    a = np.fromfile(Path(run) / "objects.bin", dtype=REC)
    w, h = a["x1"] - a["x0"], a["y1"] - a["y0"]
    keep = (w < 1.6) & (h < 1.6) & (a["y1"] > -1) & (a["y0"] < 1)  # backgrounds, sky, and what is off above or below
    return a[keep]


def frames_of(a):
    order = np.argsort(a["frame"], kind="stable")
    a = a[order]
    cuts = np.flatnonzero(np.diff(a["frame"])) + 1
    return {int(c[0]["frame"]): c for c in np.split(a, cuts) if len(c)}


def match(prev, cur, gate):
    """Greedy nearest-centre pairs (i in prev, j in cur) within gate; prev/cur are (n, 4) boxes."""
    if not len(prev) or not len(cur):
        return []
    pc = np.stack([(prev[:, 0] + prev[:, 2]) / 2, (prev[:, 1] + prev[:, 3]) / 2], 1)
    cc = np.stack([(cur[:, 0] + cur[:, 2]) / 2, (cur[:, 1] + cur[:, 3]) / 2], 1)
    d = np.hypot(pc[:, None, 0] - cc[None, :, 0], pc[:, None, 1] - cc[None, :, 1])
    out, used_i, used_j = [], set(), set()
    for k in np.argsort(d, axis=None):
        i, j = divmod(int(k), d.shape[1])
        if d[i, j] > gate:
            break
        if i in used_i or j in used_j:
            continue
        used_i.add(i), used_j.add(j), out.append((i, j))
    return out


def boxes(c):
    return np.stack([c["x0"], c["y0"], c["x1"], c["y1"]], 1).astype(np.float64)


def track(fr):
    """Tracks: dicts with id, frames [(frame, box)], over the run's frames. Also per-frame appear/vanish counts."""
    live, done, churn = {}, [], {}
    nums = sorted(fr)
    for f in nums:
        c = fr[f]
        by = {}
        for k, r in enumerate(c):
            by.setdefault(int(r["id"]), []).append(k)
        b = boxes(c)
        born = 0
        for key, idx in by.items():
            cand = [t for t in live.get(key, []) if f - t["last"] <= GONE]
            prev = np.array([t["frames"][-1][1] for t in cand]) if cand else np.zeros((0, 4))
            cur = b[idx]
            size = np.maximum(cur[:, 2] - cur[:, 0], cur[:, 3] - cur[:, 1])
            pairs = match(prev, cur, 0.08 + 0.5 * float(np.median(size)))
            got = set()
            for i, j in pairs:
                cand[i]["frames"].append((f, cur[j])), got.add(j)
                cand[i]["last"] = f
            for j in range(len(idx)):
                if j not in got:
                    t = {"id": key, "frames": [(f, cur[j])], "last": f, "verts": int(c[idx[j]]["verts"])}
                    live.setdefault(key, []).append(t)
                    born += 1
        gone = 0
        for key in list(live):
            keep = []
            for t in live[key]:
                if f - t["last"] > GONE:
                    done.append(t)
                    gone += 1
                else:
                    keep.append(t)
            live[key] = keep
        n = sum(len(v) for v in live.values())
        churn[f] = (born, gone, n)
    done += [t for v in live.values() for t in v]
    return done, churn, (nums[0], nums[-1]) if nums else (0, 0)


def cut_frames(churn):
    bad = set()
    for f, (born, gone, n) in churn.items():
        if n >= 8 and born + gone > CUT_SHARE * n:
            bad.update(range(f - CUT_GUARD, f + GONE + CUT_GUARD + 1))
    return bad


def place(box, e):
    """'strip' (wholly in a side strip, clear of the frame edge), 'edge' (reaching the frame edge or past it), 'cross'
    (over the 4:3 edge), 'inside' (wholly in the 4:3 view), with the side (-1 or 1) and the inner edge's |x|."""
    x0, x1 = box[0], box[2]
    side = 1 if x0 + x1 > 0 else -1
    inner, outer = (x0, x1) if side > 0 else (-x1, -x0)
    if outer >= 1 - TOL:
        return "edge" if inner > e - TOL else "wide", side, inner
    if inner >= e - TOL:
        return "strip", side, inner
    return ("cross" if outer > e + TOL else "inside"), side, inner


def speed(t, at_start):
    """Sideways speed of the box centre, outward positive, over the track's first (or last) frames."""
    fs = t["frames"][:4] if at_start else t["frames"][-4:]
    if len(fs) < 2:
        return 0.0
    cx = [(b[0] + b[2]) / 2 for _, b in fs]
    v = (cx[-1] - cx[0]) / max(1, fs[-1][0] - fs[0][0])
    return v if cx[0] + cx[-1] > 0 else -v


def events(run, e):
    fr = frames_of(load(run))
    tracks, churn, (lo, hi) = track(fr)
    bad = cut_frames(churn)
    ev = []
    for t in tracks:
        if len(t["frames"]) < MIN_LIFE:
            continue
        for kind, (f, box) in (("A", t["frames"][0]), ("V", t["frames"][-1])):
            if f in bad or f - lo < 2 * GONE or hi - f < 2 * GONE:
                continue
            where, side, inner = place(box, e)
            v = speed(t, kind == "A")
            moving = (v < -MOVE) if kind == "A" else (v > MOVE)  # appear moving inward, vanish moving outward
            ev.append(dict(frame=f, kind=kind, where=where, inner=float(inner), v=float(v), moving=bool(moving),
                           id=t["id"], verts=t["verts"], box=[round(float(x), 4) for x in box]))
    return ev, dict(frames=len(fr), tracks=len(tracks), cut_frames=len(bad & set(fr)))


def scan(run, e, game):
    ev, info = events(run, e)
    mv = [x for x in ev if x["moving"] and x["where"] in ("strip", "edge")]
    strip = [x for x in mv if x["where"] == "strip"]
    n = len(mv)
    score = len(strip) / n if n else 0.0
    res = dict(info, events=len(ev), moving_edge=n - len(strip), moving_strip=len(strip), score=round(score, 3),
               verdict="finding" if n >= MIN_EVENTS and score >= THRESHOLD else "clean" if n >= MIN_EVENTS else
               "too-few-events")
    lines = []
    if res["verdict"] == "finding":
        for a, b, grp in clusters(strip, 120):
            ex = max(grp, key=lambda x: abs(x["v"]))
            lines.append(f'wide-check: game="{game}" frame={a}-{b} kind=cull-4:3 detector=cull-scan score={score:.2f} '
                         f'events={len(grp)} id={ex["id"]:016x} example_frame={ex["frame"]} box={ex["box"]} '
                         f'crop=cull_{ex["frame"]}.png')
    return res, ev, lines


def clusters(ev, gap):
    ev = sorted(ev, key=lambda x: x["frame"])
    out, grp = [], []
    for x in ev:
        if grp and x["frame"] - grp[-1]["frame"] > gap:
            out.append(grp)
            grp = []
        grp.append(x)
    if grp:
        out.append(grp)
    return [(g[0]["frame"], g[-1]["frame"], g) for g in out]


def oracle(off, on, e, game):
    a, b = frames_of(load(off)), frames_of(load(on))
    common = sorted(set(a) & set(b))
    miss, stats = [], dict(frames=len(common), on_draws=0, missing_strip=0, missing_edge=0, missing_cross=0,
                           missing_inside=0, extra_off=0, frames_with_strip_miss=0)
    for f in common:
        ca, cb = a[f], b[f]
        stats["on_draws"] += len(cb)
        by = {}
        for k, r in enumerate(cb):
            by.setdefault(int(r["id"]), [[], []])[1].append(k)
        for k, r in enumerate(ca):
            by.setdefault(int(r["id"]), [[], []])[0].append(k)
        hit = 0
        for key, (ia, ib) in by.items():
            pa, pb = boxes(ca[ia]) if ia else np.zeros((0, 4)), boxes(cb[ib]) if ib else np.zeros((0, 4))
            pairs = match(pb, pa, 0.03)
            got = {i for i, _ in pairs}
            stats["extra_off"] += len(ia) - len(pairs)
            for i in range(len(ib)):
                if i in got:
                    continue
                where, side, inner = place(pb[i], e)
                where = "inside" if where == "wide" else where
                stats["missing_" + where] += 1
                if where in ("strip", "edge"):
                    hit += where == "strip"
                    miss.append(dict(frame=f, where=where, id=key, box=[round(float(x), 4) for x in pb[i]]))
        stats["frames_with_strip_miss"] += hit > 0
    lines = []
    strip = [m for m in miss if m["where"] == "strip"]
    for lo, hi, grp in clusters(strip, 30):
        ex = max(grp, key=lambda m: m["box"][2] - m["box"][0])
        lines.append(f'wide-check: game="{game}" frame={lo}-{hi} kind=cull-4:3 detector=cull-oracle '
                     f'score={len(grp) / max(1, hi - lo + 1):.2f} objects={len(grp)} id={ex["id"]:016x} '
                     f'example_frame={ex["frame"]} box={ex["box"]} crop=cull_{ex["frame"]}.png')
    return stats, miss, lines


def hist(runs, png, e):
    """Inner-edge histograms (moving appears and vanishes), one panel per run, drawn with PIL."""
    from PIL import Image, ImageDraw
    bins = np.arange(0.0, 1.201, 0.025)
    W, H, L = 640, 170, 40
    img = Image.new("RGB", (W, H * len(runs)), "white")
    d = ImageDraw.Draw(img)
    sx = (W - 2 * L) / 1.2
    for r, (label, run) in enumerate(runs):
        ev, _ = events(run, e)
        y0 = r * H
        hs = [np.histogram([x["inner"] for x in ev if x["kind"] == k and x["moving"]], bins)[0] for k in "AV"]
        top = max(1, max(int(h.max()) for h in hs))
        base = y0 + H - 30
        for k, (h, col, off) in enumerate(zip(hs, ((42, 111, 219), (224, 123, 57)), (0, 0.5))):
            for i, n in enumerate(h):
                x = L + (bins[i] + off * 0.025) * sx
                d.rectangle([x, base - n * (H - 60) / top, x + 0.0125 * sx - 1, base], fill=col)
        for v, col in ((e, (0, 0, 0)), (1.0, (150, 150, 150))):
            d.line([L + v * sx, y0 + 20, L + v * sx, base], fill=col, width=1)
        d.line([L, base, W - L, base], fill=(0, 0, 0))
        for v in (0, 0.25, 0.5, 0.75, 1.0):
            d.text((L + v * sx - 8, base + 4), f"{v:.2f}", fill=(0, 0, 0))
        d.text((L, y0 + 4), f"{label}: blue appear, orange vanish (moving); max bin {top}; line 4:3 edge, grey frame edge",
               fill=(0, 0, 0))
    img.save(png)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("mode", choices=("scan", "oracle", "hist"))
    p.add_argument("runs", nargs="+")
    p.add_argument("--edge", type=float, help="the 4:3 edge in frame half-widths (default: objects.json's, else 0.75)")
    p.add_argument("--game", default="?")
    p.add_argument("--allow", help="game.json: ids in wide_check_allow are dropped from the lines")
    a = p.parse_args()
    allow = set()
    if a.allow:
        allow = {str(x).lower() for x in json.loads(Path(a.allow).read_text(encoding="utf-8")).get("wide_check_allow",
                                                                                                    [])}
    a.edge = edge_of(a.runs[-1] if a.mode != "hist" else a.runs[0].split("=")[-1], a.edge)
    if a.mode == "hist":
        runs = [tuple(r.split("=", 1)) if "=" in r else (r, r) for r in a.runs[:-1]]
        hist(runs, a.runs[-1], a.edge)
        return 0
    if a.mode == "scan":
        res, ev, lines = scan(a.runs[0], a.edge, a.game)
        out = Path(a.runs[0])
        (out / "cull_events.json").write_text(json.dumps(ev), encoding="utf-8")
    else:
        res, ev, lines = oracle(a.runs[0], a.runs[1], a.edge, a.game)
        out = Path(a.runs[1])
        (out / "cull_oracle.json").write_text(json.dumps(ev), encoding="utf-8")
    lines = [ln for ln in lines if ln.split(" id=")[1].split()[0] not in allow]
    with open(out / "wide_check_cull.txt", "a", encoding="utf-8") as fh:
        fh.writelines(ln + "\n" for ln in lines)
    print(json.dumps(res))
    for ln in lines[:20]:
        print(ln)
    return 0


if __name__ == "__main__":
    sys.exit(main())
