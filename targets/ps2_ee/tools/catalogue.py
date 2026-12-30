"""Find every function of a stripped EE program or overlay: start, size and which compiler's layout it has.

    py -3.12 targets/ps2_ee/tools/catalogue.py PROGRAM.ELF --out entries.txt [--range LO-HI]... [--truth TABLE]

Starts are the entry, call targets, and whatever code follows the end of a function; ends come from following each
function's flow. Metrowerks aligns functions to 16 bytes and Sony's GCC to 8. --truth compares the result with the
program's symbols ("symbols") or with a tab-separated table whose header names `start` and `end` or `size`."""
import argparse
import csv
from pathlib import Path
import sys

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO))

from targets.ps2_ee import ee_image  # noqa: E402
from targets.ps2_ee.eetranslate.cfg import discover  # noqa: E402
from targets.ps2_ee.eetranslate.decode import decode  # noqa: E402


def call_targets(image, lo, hi):
    found = set()
    for pc in range(lo, hi, 4):
        w = image.word(pc)
        if w >> 26 == 3:
            t = pc & 0xf0000000 | (w & 0x3ffffff) << 2
            if t % 8 == 0:
                found.add(t)
    return found


def last_address(image, start, limit):
    """End of the function at start: past the last delay slot its flow reaches below limit, or None if it is not code."""
    try:
        nodes, _ = discover(image, start, limit, tails=True)
    except ValueError as error:
        if "reserved" in str(error) or "branch in a delay" in str(error) or "unmapped" in str(error):
            return None
        return limit                 # an unreadable jump table: its cases reach to the next known start
    end = start
    for pc, ins in nodes.items():
        end = max(end, pc + 8 if ins.control else pc + 4)
    return min(end, limit)


def code_end(image, lo, hi):
    """Past the last function some call reaches, starting from the program's first code."""
    end, seen = min(lo + 0x1000, hi), lo
    while seen < end:
        targets = [t for t in call_targets(image, seen, end) if lo <= t < hi]
        seen = end
        for t in targets:
            if t >= end:
                end = max(end, last_address(image, t, min(t + 0x8000, hi)) or t)
    return end


def skip_padding(image, pc, hi):
    while pc < hi and image.word(pc) == 0:
        pc += 4
    return pc


def catalogue(image, ranges, entry=None, overlay=None):
    """[(start, end)] over the code ranges, in order, without gaps other than padding. overlay: the one of them that is
    an overlay's; a call into it from outside may mean another overlay, so only its own calls name starts there."""
    starts = {entry} if entry else set()
    for lo, hi in ranges:
        own = (lo, hi) == overlay
        starts |= {t for t in call_targets(image, lo, hi) if own or not overlay or not overlay[0] <= t < overlay[1]}
    rows = []
    for lo, hi in ranges:
        known = sorted(t for t in starts if lo <= t < hi) + [hi]
        k, pc = 0, skip_padding(image, lo, hi)
        while pc < hi:
            while known[k] <= pc:
                k += 1
            end = last_address(image, pc, known[k])
            if end is None:
                pc = known[k]        # data between functions
                continue
            rows.append((pc, end))
            pc = skip_padding(image, end, hi)
            pc += -pc % 8 if pc < known[k] and image.word(pc + -pc % 8 if pc + -pc % 8 < hi else pc) else 0
    return rows


def compiler(image, start, end):
    """"metrowerks", "gcc" or "unknown": GCC code starts at 8 of 16 half the time and saves registers with sd."""
    if start % 16:
        return "gcc"
    for pc in range(start, min(end, start + 0x80), 4):
        w = image.word(pc)
        if w >> 21 == 0x3fd and 16 <= (w >> 16 & 31) < 24:     # sq s0-s7, n(sp)
            return "metrowerks"
        if w >> 21 == 0x7fd and 16 <= (w >> 16 & 31) < 24:     # sd s0-s7, n(sp)
            return "gcc"
    return "unknown"


def truth_table(image, name):
    if name == "symbols":
        return {a: a + n for a, n, _ in image.symbols}
    with open(name, encoding="utf-8", newline="") as f:
        rows = list(csv.DictReader(f, delimiter="\t"))
    return {int(r["start"], 16): int(r["end"], 16) if r.get("end") else int(r["start"], 16) + int(r["size"]) for r in rows}


def compare(image, rows, truth, ranges):
    truth = {a: e for a, e in truth.items() if any(lo <= a < hi for lo, hi in ranges)}
    mine = dict(rows)
    both = set(mine) & set(truth)

    def trimmed(start, end):
        while end - 4 > start and image.word(end - 4) == 0 and not decode(image.word(end - 8), end - 8).control:
            end -= 4
        return end
    same = sum(trimmed(a, truth[a]) == trimmed(a, mine[a]) for a in both)
    print(f"truth {len(truth)} functions: {len(both)} starts found, {len(truth) - len(both)} missed, "
          f"{len(mine) - len(both)} extra; {same} of the found ones end at the same place")
    print("  missed", " ".join(f"{a:x}" for a in sorted(set(truth) - set(mine))[:8]))
    print("  extra", " ".join(f"{a:x}" for a in sorted(set(mine) - set(truth))[:8]))
    print("  other end", " ".join(f"{a:x}:{mine[a]:x}/{truth[a]:x}" for a in sorted(both)
                                  if trimmed(a, truth[a]) != trimmed(a, mine[a]))[:200])


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("program", type=Path)
    p.add_argument("--range", action="append", default=[], help="code range LO-HI in hex; default: found from the calls")
    p.add_argument("--truth")
    p.add_argument("--out", type=Path)
    args = p.parse_args()
    image = ee_image.load(args.program)
    ranges = [tuple(int(v, 16) for v in r.split("-")) for r in args.range]
    if not ranges:
        seg = image.find(image.entry)
        ranges = [(image.entry & ~15 | 8, code_end(image, image.entry, seg.base + len(seg.data)))]
    rows = catalogue(image, ranges, image.entry)
    kinds = [compiler(image, *row) for row in rows]
    print("code " + ", ".join(f"{lo:x}-{hi:x}" for lo, hi in ranges) + f": {len(rows)} functions, "
          + ", ".join(f"{kinds.count(k)} {k}" for k in ("metrowerks", "gcc", "unknown")))
    if args.truth:
        compare(image, rows, truth_table(image, args.truth), ranges)
    if args.out:
        args.out.write_text("".join(f"{a:08x} {e:08x} {k}\n" for (a, e), k in zip(rows, kinds)), newline="\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
