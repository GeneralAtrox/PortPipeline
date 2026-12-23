"""The widescreen artifact check's gate and its image detector on pictures (port/base/wide_check.h).

  gate  RUN_DIR [--game-json PATH]   read RUN_DIR/wide_check.txt, drop the findings game.json "wide_check_allow" lists,
                                     print one line per finding and exit 1 if any is left (2 if the run wrote no result)
  image PNG... [--screen X0,X1]      the seam detector on finished frames (the same measure as wide_check_image.c),
                                     for any port's --shot pictures or a screenshot; one line per frame that fails

game.json "wide_check_allow" is a list of {"detector": "draw|seam|unfilled", "kind": "flat-4:3|...", "id": "hex",
"frames": [first, last], "why": "..."}; every key given must match (kind and id are searched in the finding's text).
An intentional 4:3 menu, a letterboxed cutscene or a pillarboxed movie goes there, with its reason.

Nearest existing: port/tools/wide_cull.py - writes game.json wide_cull's wrappers; it does not read a run's output.
"""
import argparse
import json
import re
import sys
from pathlib import Path

LINE = re.compile(r"wide-check: game=\"(?P<game>[^\"]*)\" frame=(?P<a>\d+)-(?P<b>\d+) frames=(?P<n>\d+) "
                  r"detector=(?P<det>\S+) id=(?P<id>[0-9a-f]+) (?P<text>.*)")
SEAM_T, SEAM_F, SEAM_K, SEAM_R, SEAM_BLACK = 6.0, 0.5, 4, 2.0, 16.0  # wide_check_image.c


def findings(run_dir):
    path = Path(run_dir) / "wide_check.txt"
    if not path.is_file():
        return None
    out = []
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        m = LINE.match(line)
        if m:
            out.append(m.groupdict())
    return out


def allowed(f, rules):
    for r in rules:
        if r.get("detector") not in (None, f["det"]):
            continue
        if r.get("id") and r["id"].lower() != f["id"]:
            continue
        if r.get("kind") and f"kind={r['kind']}" not in f["text"]:
            continue
        if r.get("frames") and not (r["frames"][0] <= int(f["a"]) and int(f["b"]) <= r["frames"][1]):
            continue
        return r.get("why", "allowed")
    return None


def gate(args):
    found = findings(args.run_dir)
    if found is None:
        print(f"wide-check gate: no result in {args.run_dir} (was --wide-check given?)")
        return 2
    rules = []
    if args.game_json:
        rules = json.loads(Path(args.game_json).read_text(encoding="utf-8")).get("wide_check_allow", [])
    bad = 0
    for f in found:
        why = allowed(f, rules)
        bad += why is None
        tag = f"ALLOWED ({why})" if why else "FAIL"
        print(f"{tag} {f['game']} frames {f['a']}-{f['b']} ({f['n']}) {f['det']} {f['id']} {f['text'][:220]}")
    print(f"wide-check gate: {len(found)} finding(s), {bad} not allowed -> {'FAIL' if bad else 'PASS'}")
    return 1 if bad else 0


def seam_edge(px, b, d, t):
    """One edge of a frame (numpy HxWx3, float): inside begins at column b and runs d. (share, sign, channel, step)."""
    import numpy as np

    def step(c):
        return 0.5 * (px[:, c] + px[:, c + d]) - 0.5 * (px[:, c - d] + px[:, c - 2 * d])

    if b - SEAM_K - 3 < 0 or b + SEAM_K + 3 >= px.shape[1]:
        return 0.0, 1, 0, 0.0
    s, c1, c2 = step(b), step(b + SEAM_K * d), step(b - SEAM_K * d)
    vote = (np.abs(s) >= t) & (np.abs(s) >= SEAM_R * np.maximum(np.abs(c1), np.abs(c2)))
    best = (0.0, 1, 0, 0.0)
    for ch in range(3):
        pos, neg = vote[:, ch] & (s[:, ch] > 0), vote[:, ch] & (s[:, ch] < 0)
        share = max(pos.sum(), neg.sum()) / px.shape[0]
        if share > best[0]:
            sel = pos if pos.sum() >= neg.sum() else neg
            best = (float(share), 1 if pos.sum() >= neg.sum() else -1, ch, float(s[sel, ch].mean()) if sel.any() else 0)
    return best


def seam(px, x0, x1, t=SEAM_T):
    """(score, left, right) for a frame whose 4:3 screen spans columns x0..x1 (exclusive)."""
    left, right = seam_edge(px, x0, 1, t), seam_edge(px, x1 - 1, -1, t)
    return (min(left[0], right[0]) if left[1] == right[1] else 0.0), left, right


def screen_columns(w, h):
    wk = max(1.0, w / h * 0.75)
    sw = int(w / wk + 0.5)
    return (w - sw) // 2, (w - sw) // 2 + sw


def image(args):
    import numpy as np
    from PIL import Image
    fails = 0
    for name in args.png:
        px = np.asarray(Image.open(name).convert("RGB"), dtype=np.float32)
        if args.screen:
            x0, x1 = (int(v) for v in args.screen.split(","))
        else:
            x0, x1 = screen_columns(px.shape[1], px.shape[0])
        if args.rows:
            r0, r1 = (int(v) for v in args.rows.split(","))
            px = px[r0:r1]
        score, l, r = seam(px, x0, x1)
        bad = score >= SEAM_F
        out = (px[:, x0 - 2:x0].mean(), px[:, x1:x1 + 2].mean())
        kind = "edge-to-black" if max(out) < SEAM_BLACK else "tint"
        fails += bad
        if bad or args.all:
            print(f"{'SEAM' if bad else 'ok  '} {name} kind={kind} score={score:.2f} left={l[0]:.2f}{'+-'[l[1] < 0]} "
                  f"right={r[0]:.2f}{'+-'[r[1] < 0]} channel={'RGB'[l[2]]} step={l[3]:.1f}/{r[3]:.1f} "
                  f"screen={x0}-{x1}")
    print(f"wide-check image: {len(args.png)} frame(s), {fails} with a seam")
    return 1 if fails else 0


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    g = sub.add_parser("gate")
    g.add_argument("run_dir")
    g.add_argument("--game-json")
    i = sub.add_parser("image")
    i.add_argument("png", nargs="+")
    i.add_argument("--screen", help="the 4:3 screen's columns X0,X1 (default: the frame's middle 4:3)")
    i.add_argument("--rows", help="only rows R0,R1 (a screenshot with a title bar or bars)")
    i.add_argument("--all", action="store_true", help="a line for every frame, not only failures")
    args = p.parse_args()
    return gate(args) if args.cmd == "gate" else image(args)


if __name__ == "__main__":
    sys.exit(main())
