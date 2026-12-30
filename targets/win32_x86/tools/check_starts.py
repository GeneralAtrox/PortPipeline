"""Measures find_starts.py against a symbol list, for an executable whose functions are known (a decompilation project's
dtk symbols.txt: `name = .text:0xADDR; // type:function size:0xN`). The finder never sees the list.

usage: python check_starts.py LIST.tsv symbols.txt EXE [--show N]
Truth: every type:function row. type:label rows are other names or points inside a function: a start on one is counted
apart, neither right nor false. A start outside every listed function's extent is "unlisted" (the list has a hole
there), also apart. A false start lies inside a listed function. Catch blocks, SEH filters, handlers and __finally bodies (kind) are not function
starts and are left out. The list's sizes hold the padding after a function: an end is right when it is the list's end
or when only padding (at most 15 bytes of CC, 90 or 00, or up to a 16-byte boundary) lies between. EXE gives the bytes.
"""
import argparse
import bisect
import collections
import json
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "translator"))
from winx86 import pe  # noqa: E402

ROW = re.compile(r"(.+) = \.text:0x([0-9A-Fa-f]+); // type:(function|label)(?: size:0x([0-9A-Fa-f]+))?")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("list")
    ap.add_argument("symbols")
    ap.add_argument("exe")
    ap.add_argument("--show", type=int, default=0)
    a = ap.parse_args()
    truth, labels = {}, set()
    for ln in pathlib.Path(a.symbols).read_text(encoding="utf-8").splitlines():
        m = ROW.match(ln)
        if m and m[3] == "function":
            truth[int(m[2], 16)] = (m[1], int(m[4] or "0", 16))
        elif m:
            labels.add(int(m[2], 16))
    d = pathlib.Path(a.exe).read_bytes()
    x = pe.parse(d)
    img, base = pe.image(d, x), x["base"]
    rows = [ln.split("\t") for ln in pathlib.Path(a.list).read_text().splitlines()[1:]]
    got = {int(r[0], 16): (int(r[1], 16), r[3], r[4], r[5]) for r in rows if r[5] not in ("catch", "filter", "handler", "finally")}
    order = sorted(truth)

    def owner(x):
        k = bisect.bisect_right(order, x) - 1
        return order[k] if k >= 0 and x < order[k] + truth[order[k]][1] else None

    stat, wrong = collections.defaultdict(collections.Counter), collections.defaultdict(list)
    for x, (end, grade, ev, _) in got.items():
        kind = "right" if x in truth else "label" if x in labels else "false" if owner(x) is not None else "unlisted"
        for k in (grade, grade + ": " + ev):
            stat[k][kind] += 1
        if kind in ("false", "unlisted"):
            wrong[grade + " " + kind].append((x, ev, truth[owner(x)][0] if owner(x) is not None else ""))
        if kind == "right" and truth[x][1]:
            te = x + truth[x][1]
            pad = img[end - base:te - base] if end <= te < end + 16 else b"x"
            how = "end right" if not pad.strip(b"\x90\xcc\0") else "end right, junk in padding" if te % 16 == 0 and pad != b"x" else "end short" if end < te else "end long"
            stat[grade][how] += 1
            stat[grade + ": " + ev][how] += 1
            if not how.startswith("end right"):
                wrong[grade + " " + how].append((x, "%x not %x" % (end, te), truth[x][0]))
    proven = {x for x, g in got.items() if g[1] == "proven"}
    missed = [x for x in order if x not in got]
    n = len(truth)
    judged = stat["proven"]["right"] + stat["proven"]["false"] + stat["proven"]["unlisted"]
    print(json.dumps(dict(
        truth=n, found=n - len(missed), found_pct=round(100 * (n - len(missed)) / n, 2),
        found_proven=len(proven & set(truth)), found_proven_pct=round(100 * len(proven & set(truth)) / n, 2),
        missed=len(missed), false_among_proven_pct=round(100 * stat["proven"]["false"] / max(1, judged), 3)), indent=1))
    for k in sorted(stat, key=lambda k: (":" in k, -sum(stat[k].values()))):
        if ":" not in k or sum(stat[k].values()) >= 5 or stat[k]["false"]:
            print("  %-44s %s" % (k, dict(stat[k])))
    if a.show:
        wrong["missed"] = [(x, "", truth[x][0]) for x in missed]
        for k, v in sorted(wrong.items()):
            print("--", k, len(v))
            for x, ev, nm in v[::max(1, len(v) // a.show)][:a.show]:
                print("   %08x %-28s %s" % (x, ev, nm[:90]))


if __name__ == "__main__":
    main()
