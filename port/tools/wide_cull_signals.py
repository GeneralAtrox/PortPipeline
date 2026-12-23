"""The cull check's per-run signals, for a verdict that needs no knowledge of the game's cull functions.

  wide_cull_signals.py WIDE_RUN [NARROW_RUN]

WIDE_RUN is a run at a wide shape, NARROW_RUN the same input at 4:3 (both --wide-check, objects.bin). Per run:
  scan       the moving appear/vanish score of wide_cull_check.scan (strip / (strip + edge)) and its event count
  strip      share of object draws lying wholly in a side strip (between the 4:3 edge and the frame edge)
  outside    share of object draws lying wholly beyond the frame's edge (the game submits more than is shown)
  inner      histogram of each draw's inner edge |x| in bands of 0.05 (where the drawn world stops)
Nearest existing: wide_cull_check.py - its scan uses only appear/vanish events; this adds where draws stop and the
4:3 run's draws beyond the view, and is kept apart so that file stays under 400 lines.
"""
import json
import sys

import numpy as np

import wide_cull_check as W


def draw_shares(run, e):
    a = W.load(run)
    if not len(a):
        return dict(draws=0)
    x0, x1 = a["x0"].astype(np.float64), a["x1"].astype(np.float64)
    right = x0 + x1 > 0
    inner = np.where(right, x0, -x1)
    outer = np.where(right, x1, -x0)
    beyond = inner >= 1 - W.TOL
    strip = (inner >= e + W.TOL) & ~beyond
    frames = len(np.unique(a["frame"]))
    hist = np.histogram(np.clip(inner, -0.2, 1.5), np.arange(-0.2, 1.501, 0.05))[0]
    return dict(draws=int(len(a)), frames=frames, strip=round(float(strip.mean()), 4),
                outside=round(float(beyond.mean()), 4), near_edge=round(float(((outer > e - W.TOL) & (inner < e)).mean()), 4),
                inner_hist=[int(v) for v in hist])


def inner_edges(run):
    a = W.load(run)
    x0, x1 = a["x0"].astype(np.float64), a["x1"].astype(np.float64)
    return np.where(x0 + x1 > 0, x0, -x1)


SUPPORT = 200  # 4:3-run draws wholly beyond the view needed before the shapes are compared


def beyond_view(wide, narrow):
    """Where the game's cull edge lies, from what each run draws beyond its own picture. A draw wholly past the frame's
    edge is never seen: only the game's cull decides whether it is drawn. At 4:3 the game draws a share T43(1) of its
    objects wholly past the view. Wide, a game that culls against the wide view does the same at the wide frame's edge,
    Twide(1) ~ T43(1); a game that still culls against its 4:3 view draws past the wide edge only what lies past 1/e of
    the 4:3 view, Twide(1) ~ T43(1/e). r = (Twide(1) - T43(1/e)) / (T43(1) - T43(1/e)) is 0 for a 4:3 cull and 1 for a
    wide one, whatever the game; 0.5 is the midpoint, not a tuned number."""
    e = W.edge_of(wide)
    iw, i43 = inner_edges(wide), inner_edges(narrow)
    tw, t1, tk = (iw >= 1).mean(), (i43 >= 1).mean(), (i43 >= 1 / e).mean()
    n = int((i43 >= 1).sum())
    r = (tw - tk) / (t1 - tk) if n >= SUPPORT and t1 > tk else None
    return dict(r=None if r is None else round(float(r), 3), support=n, t_wide=round(float(tw), 4),
                t43=round(float(t1), 4), t43_far=round(float(tk), 5),
                verdict="not enough beyond-view draws" if r is None else "culls to 4:3" if r < 0.5 else "clean")


CLIFF = 5.0   # a cull: draws drop this many times over 0.1 of width (measured: Power Stone 2 4:3 run 11.5-33 and
              # wide run 47.6 with its cull list off, 1.8 with it on; 9 clean N64 games at most 3.9)
MIN_BEFORE = 100  # draws just before a drop needed to judge it
BINS = np.arange(-0.2, 1.6001, 0.025)  # inner-edge histogram bins, in frame half-widths


def histogram(run):
    return [int(v) for v in np.histogram(inner_edges(run), BINS)[0]]


def drop(h, at):
    """Draws in the 0.1 of width before `at` against the 0.1 after, from a stored histogram."""
    i = int(round((at - BINS[0]) / 0.025))
    before, after = int(sum(h[max(0, i - 4):i])), int(sum(h[i:i + 4]))
    return (before + 1) / (after + 1), before, after


def cliff(h, e):
    """The 4:3 run's cull edge: the place in (1, 1/e) where draws wholly past the view drop most sharply. A game that
    culls near its 4:3 view has a cliff there; scenery that merely thins out to the side does not."""
    best = dict(ratio=0.0, at=None, before=0, after=0)
    for at in np.arange(1.0, 1 / e - 0.02 + 1e-9, 0.025):
        ratio, before, after = drop(h, at)
        if before >= MIN_BEFORE and ratio > best["ratio"]:
            best = dict(ratio=round(ratio, 1), at=round(float(at), 3), before=before, after=after)
    return best


def judge(h_wide, h43, e):
    """Three ways, with no knowledge of the game's code. The 4:3 run shows where the game's cull stops drawing past
    its view (a cliff at c, in its own half-widths). Still culling against 4:3 in the wide frame, the same set is drawn,
    squeezed by e: the wide run stops at c*e, inside the frame. Culling against the wide view, the wide run goes on
    past c*e. So: no cliff in (1, 1/e) -> clean (the game draws past the wide frame); a cliff that the wide run repeats
    at c*e -> culls to 4:3; a cliff the wide run does not repeat -> clean (its cull follows the wide view)."""
    cl = cliff(h43, e)
    if cl["at"] is None:
        return dict(verdict="not enough", cliff=0.0, cliff_at=None, wide_drop=None, stops_at=None)
    if cl["ratio"] < CLIFF:
        return dict(verdict="clean", cliff=cl["ratio"], cliff_at=cl["at"], wide_drop=None, stops_at=None)
    at = cl["at"] * e
    wr, before, _ = drop(h_wide, at)
    if before < MIN_BEFORE:
        return dict(verdict="not enough", cliff=cl["ratio"], cliff_at=cl["at"], wide_drop=None, stops_at=None)
    word = "culls to 4:3" if wr >= CLIFF else "clean"
    return dict(verdict=word, cliff=cl["ratio"], cliff_at=cl["at"], wide_drop=round(wr, 1),
                stops_at=round(float(at), 3) if word == "culls to 4:3" else None)


def verdict(wide, narrow):
    e = W.edge_of(wide)
    hw, hn = histogram(wide), histogram(narrow)
    v = judge(hw, hn, e)
    v.update(r=beyond_view(wide, narrow)["r"], edge=e, hist_wide=hw, hist_43=hn)
    return v


def signals(wide, narrow=None):
    e = W.edge_of(wide)
    res, _, _ = W.scan(wide, e, "?")
    out = {"edge": e, "wide": dict(draw_shares(wide, e), scan=res["score"], events=res["moving_strip"] + res["moving_edge"])}
    if narrow:
        out["narrow"] = draw_shares(narrow, W.edge_of(narrow))
        out["beyond"] = beyond_view(wide, narrow)
        out["verdict"] = verdict(wide, narrow)
    return out


if __name__ == "__main__":
    print(json.dumps(signals(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else None)))
