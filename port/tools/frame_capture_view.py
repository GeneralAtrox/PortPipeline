"""Reads a frame capture (port/base/frame_capture.h) from a dump's bundle or its <dump>_frame folder and prints what drew, what was skipped
and why, and the clears, copies and target switches in order.

    py -3.12 port/tools/frame_capture_view.py <bundle.zip or folder> [--draws] [--pair GROUP] [--json]

A bundle is read in place, nothing is unpacked. --draws lists every record one a line; --pair the draws of one group in full (the names the
table prints: a shader pair VS,PS, or the primitive when a kit has no shaders to name); --json the summary as JSON.
Console-free: a draw is drawn unless it says "drawn": false; a skip record is a draw that was left. Any other kind a kit adds is counted
and shown as it is.

Nearest existing: the kits' --dump-frames and XB_DUMP_STAGES - pictures of whole frames only, with no draw records to read.
"""
import argparse
import collections
import json
import pathlib
import sys

import scene_bundle

PASSES = ("clear", "copy", "resolve", "present", "task", "pass")
KNOWN = PASSES + ("draw", "skip", "unreadable")


def parse(numbers, lines):
    try:
        summary = json.loads(numbers) if numbers else {}
    except ValueError:
        summary = {}
    recs = []
    for n, line in enumerate(lines.splitlines()):
        try:
            recs.append(json.loads(line))
        except ValueError:
            recs.append({"n": n, "k": "unreadable", "text": line[:200]})
    return summary, recs


def load(path):
    """(where, summary, records, pictures) of a bundle, a frame folder or a loose dump's .json"""
    path = pathlib.Path(path)
    if path.suffix.lower() == ".zip":
        with scene_bundle.open_bundle(path) as z:
            names = [n[6:] for n in z.namelist() if n.startswith("frame/")]
            if "frame.jsonl" not in names:
                why = scene_bundle.doc(z, "manifest.json").get("capabilities", {}).get("frame_capture", "not held")
                raise scene_bundle.BundleError(f"{path}: no frame capture in this bundle ({why})")
            s, recs = parse(scene_bundle.text(z, "frame/summary.json"), scene_bundle.text(z, "frame/frame.jsonl"))
        return f"{path} frame/", s, recs, [n for n in names if n.endswith((".png", ".bmp"))]
    if path.suffix == ".json" and path.is_file():   # the scene dump's json: its capture names the folder
        path = pathlib.Path(json.loads(path.read_text(encoding="utf-8"))["capture"]["frame_capture"])
    if not (path / "frame.jsonl").is_file():
        raise scene_bundle.BundleError(f"{path}: no frame.jsonl here")
    numbers = path / "summary.json"
    s, recs = parse(numbers.read_text(encoding="utf-8") if numbers.exists() else "",
                    (path / "frame.jsonl").read_text(encoding="utf-8", errors="replace"))
    return str(path), s, recs, sorted(p.name for p in path.iterdir() if p.suffix in (".png", ".bmp"))


def drawn(r):
    return r.get("k") == "draw" and r.get("drawn", True)


def why(r):
    return str(r.get("why") or r.get("reason") or "no reason given")


def group(r):
    if "vs" in r or "ps" in r:
        return f"{r.get('vs', '?')},{r.get('ps', '?')}"
    return str(r.get("prim", "?"))


def target(r):
    """What a draw goes into, in a few words: kits name it as a word, a number or an object"""
    t = r.get("rt0", r.get("target"))
    if not isinstance(t, dict):
        return "" if t is None else str(t)
    words = [str(t["id"])] if "id" in t else []
    words += [f"{t.get('w')}x{t.get('h')}"] if "w" in t else []
    return " ".join(words + [f"{k} {t[k]}" for k in ("fmt", "guest_fmt", "exp_bias", "clamp") if k in t])


def summarise(recs):
    draws = [r for r in recs if r.get("k") in ("draw", "skip")]
    left = [r for r in draws if not drawn(r)]
    groups = collections.OrderedDict()
    for r in draws:
        g = groups.setdefault(group(r), {"drawn": 0, "left": 0, "verts": 0, "why": collections.Counter(), "first": r.get("n"), "refused": ""})
        g["refused"] = g["refused"] or str(r.get("vs_refused") or r.get("ps_refused") or "")
        if drawn(r):
            g["drawn"] += 1
            g["verts"] += r.get("verts", r.get("vtx_count", 0)) or 0
        else:
            g["left"] += 1
            g["why"][why(r)] += 1
    passes, last = [], None
    for r in recs:   # the order of targets drawn into, clears and copies: the frame's passes
        k = r.get("k")
        if drawn(r):
            key = (r.get("pass_id"), target(r))
            if key != last:
                passes.append({"n": r.get("n"), "pass": "draw into", "target": key[1], "id": key[0], "draws": 0})
                last = key
            passes[-1]["draws"] += 1
        elif k in PASSES:
            passes.append({"n": r.get("n"), "pass": k, "record": {a: b for a, b in r.items() if a not in ("n", "k")}})
            last = None
    other = collections.Counter(r.get("k", "?") for r in recs if r.get("k") not in KNOWN)
    return {"records": len(recs), "draws": len(draws), "drawn": len(draws) - len(left), "groups": groups, "passes": passes,
            "left": collections.Counter(why(r) for r in left),
            "unexpected": collections.Counter(why(r) for r in left if r.get("expected") is False),
            "other": other, "unreadable": sum(1 for r in recs if r.get("k") == "unreadable")}


def brief(rec):
    text = json.dumps(rec, separators=(",", ":"))
    return text if len(text) < 230 else text[:227] + "..."


def report(where, summary, recs, pictures, s):
    print(f"frame {summary.get('frame', '?')}: {s['records']} records, {s['draws']} draws ({s['drawn']} drawn, {s['draws'] - s['drawn']} "
          f"skipped), {len(pictures)} pictures" + (", CUT SHORT" if summary.get("truncated") else "")
          + (f", {s['unreadable']} UNREADABLE records" if s["unreadable"] else ""))
    if not recs:
        print("nothing was drawn or recorded in this frame")
    if s["left"]:
        print("\nskipped, by reason:")
        for text, n in s["left"].most_common():
            print(f"  {n:6}  {text}" + ("   NOT EXPECTED" if s["unexpected"].get(text) else ""))
    if s["passes"]:
        print("\npasses in order (draws into a target, clears, copies):")
    for p in s["passes"]:
        if p["pass"] == "draw into":
            print(f"  #{p['n']!s:<6} {p['draws']} draws into {p['target'] or 'the frame'}" + ("" if p["id"] is None else f", pass {p['id']}"))
        else:
            print(f"  #{p['n']!s:<6} {p['pass']} {brief(p['record'])}")
    if s["groups"]:
        print("\ngroups (shader pair vs,ps, or primitive): drawn / skipped, vertices, first record, why skipped:")
    for k, g in sorted(s["groups"].items(), key=lambda x: -(x[1]["drawn"] + x[1]["left"])):
        print(f"  {k:<20} {g['drawn']:5} / {g['left']:<5} {g['verts']:8}  #{g['first']!s:<6} " + "; ".join(f"{w} x{n}" for w, n in g["why"].items())
              + (f"  NOT CONVERTED: {g['refused']}" if g["refused"] else ""))
    for k, n in s["other"].items():
        print(f"\n{n} {k} records, the first:")
        for r in [r for r in recs if r.get("k", "?") == k][:3]:
            print("  " + brief(r))
    print(f"\npictures: {', '.join(pictures) or 'none'}\nin {where}\none group in full: --pair GROUP; every record: --draws")


def main(argv=None):
    ap = argparse.ArgumentParser(description=" ".join(__doc__.split("\n\n")[0].split()))
    ap.add_argument("capture", help="a bundle (.zip), a <dump>_frame folder or a loose dump's .json")
    ap.add_argument("--draws", action="store_true")
    ap.add_argument("--pair")
    ap.add_argument("--json", action="store_true")
    a = ap.parse_args(argv)
    try:
        where, summary, recs, pictures = load(a.capture)
    except scene_bundle.BundleError as e:
        print(e)
        return 2
    s = summarise(recs)
    if a.json:
        print(json.dumps({"summary": summary, "pictures": pictures, "capture": s}, indent=1))
    elif a.draws:
        print("\n".join(json.dumps(r, separators=(",", ":")) for r in recs))
    elif a.pair:
        print("\n".join(json.dumps(r, indent=1) for r in recs if r.get("k") in ("draw", "skip") and group(r) == a.pair))
    else:
        report(where, summary, recs, pictures, s)
    return 0


if __name__ == "__main__":
    sys.stdout.reconfigure(errors="replace")
    sys.exit(main())
