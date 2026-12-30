"""Judge a seeded sample of a program's functions, spread by size. One JSON row per function, counts at the end.

    py -3.12 targets/ps2_ee/tools/sample.py PROGRAM.ELF --count 150 --seed 1 --work FOLDER [--entries FILE]
        [--addr HEX,HEX] [--from HEX] [--to HEX] [--part 0/3]

Functions come from the file's symbols, or from an entries file (tools/project.py), whose named library functions are
left out. --from and --to keep the functions between two addresses, e.g. an overlay's. The program is only read. --part
runs one of several equal shares, so the shares can run side by side."""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import random
import re
import shutil
import sys
import time

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO))

from targets.ps2_ee import ee_bounds, ee_check, ee_compare, ee_image  # noqa: E402
from targets.ps2_ee.eetranslate.cfg import discover  # noqa: E402
from targets.ps2_ee.eetranslate.emit import emit, heads  # noqa: E402

VECTORS, BATCH = 48, 60


def spread(functions, count, seed):
    """`count` functions, the same number from each tenth of the size order."""
    ordered = sorted(functions, key=lambda f: (f[1], f[0]))
    rnd, chosen = random.Random(seed), []
    for k in range(10):
        part = ordered[len(ordered)*k//10:len(ordered)*(k+1)//10]
        chosen += rnd.sample(part, min(len(part), count*(k+1)//10 - count*k//10))
    return sorted(chosen)


def prepare(image, start, size, gp):
    row = dict(start=f"{start:08x}", size=size)
    try:
        nodes, tables = discover(image, start, start + size)
        source = emit(nodes, tables, f"fn_{start:08x}")
    except ValueError as error:
        text = str(error)
        why = re.sub(r" at [0-9a-f]{8}| [0-9a-f]{8} at [0-9a-f]{8}", "", text)
        return dict(row, verdict="REFUSED", why=why), None, None
    began, marks = time.monotonic(), heads(nodes, tables)
    count = ee_compare.enough(2*VECTORS, len(marks))
    rows, visited, why = ee_compare.suite(image, start, start + size, start*1000003, count, gp)
    row.update(vectors=len(rows), blocks=len(marks), blocks_hit=len(marks & visited), dropped=why,
               seconds=round(time.monotonic() - began, 1))
    if len(rows) < count:
        return dict(row, verdict="NO VECTORS", why=max(why, key=why.get, default="none")), None, None
    return row, source, rows


def judge(cfg, folder, ready):
    """Fill in the verdicts of [(row, source, vectors)]."""
    try:
        exe = ee_check.build(cfg, folder, [source for _, source, _ in ready])
    except ValueError as error:
        bad = {int(k) for k in re.findall(r"^guest(\d+)\.c\(\d+\)", str(error), re.M)}
        if not bad:
            raise
        for k in bad:
            ready[k][0].update(verdict="FAIL", why="does not build: " + str(error)[:300])
        ready = [item for k, item in enumerate(ready) if k not in bad]
        return judge(cfg, folder, ready) if ready else None
    for (row, _, _), errors in zip(ready, ee_check.run(exe, [rows for _, _, rows in ready])):
        failed = [e for e in errors if e]
        row.update(verdict="FAIL" if failed else "PASS", failing=len(failed))
        if failed:
            row["why"] = failed[0]


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("program", type=Path)
    p.add_argument("--entries", type=Path)
    p.add_argument("--from", dest="low", type=lambda x: int(x, 16), default=0)
    p.add_argument("--to", dest="high", type=lambda x: int(x, 16), default=1 << 32)
    p.add_argument("--count", type=int, default=150)
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--addr", default="")
    p.add_argument("--part", default="0/1")
    p.add_argument("--work", type=Path, required=True)
    p.add_argument("--keep", action="store_true", help="keep the build folders")
    args = p.parse_args()
    cfg = json.loads((REPO/"config.local.json").read_text())
    image = ee_image.load(args.program)
    functions = sorted({(a, n) for a, n, _ in image.symbols})
    if args.entries:
        functions = [(a, e - a) for a, e, _, name in ee_bounds.read_entries(args.entries) if args.addr or not name]
    if args.addr:
        wanted = [int(a, 16) for a in args.addr.split(",")]
        chosen = sorted({tuple(max(f for f in functions if f[0] <= a)) for a in wanted})
    else:
        chosen = spread([f for f in functions if f[1] >= 8 and args.low <= f[0] < args.high], args.count, args.seed)
    k, n = map(int, args.part.split("/"))
    gp, results, ready = ee_compare.find_gp(image), [], []
    chosen = chosen[k::n]
    for number, (start, size) in enumerate(chosen, 1):
        row, source, rows = prepare(image, start, size, gp)
        results.append(row)
        if source:
            ready.append((row, source, rows))
        if ready and (len(ready) == BATCH or number == len(chosen)):
            folder = args.work/f"build{k}-{os.getpid()}"
            judge(cfg, folder, ready)
            ready = []
            if not args.keep:
                shutil.rmtree(folder, ignore_errors=True)
    if ready:
        judge(cfg, args.work/f"build{k}-{os.getpid()}", ready)
    args.work.mkdir(parents=True, exist_ok=True)
    (args.work/f"results{k}.json").write_text(json.dumps(results, indent=0))
    counts = Counter(r["verdict"] for r in results)
    print(f"{args.program.name} part {args.part}: {len(results)} functions, " + ", ".join(f"{v} {c}" for v, c in counts.items()))
    for (verdict, why), c in Counter((r["verdict"], r.get("why")) for r in results if r["verdict"] != "PASS").most_common(20):
        where = next(r["start"] for r in results if r.get("why") == why)
        print(f"  {c:4} {verdict}: {str(why)[:170]} (first {where})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
