"""Planted faults: one wrong token at a time in the runtime or in translated C, and the judge must reject every one.

    py -3.12 targets/ps2_ee/tools/plants.py runtime --count 200 --seed 1 --work FOLDER [--part 0/3]
    py -3.12 targets/ps2_ee/tools/plants.py translated PROGRAM.ELF --count 60 --seed 1 --work FOLDER [--part 0/3]

runtime: judged on tools/corpus.py's programs. translated: `count` functions of a program (--entries as in sample.py),
three faults each, only in blocks the vectors reach. Survivors are printed with their place: each needs a reason."""
import argparse
import json
import os
from pathlib import Path
import pickle
import random
import re
import shutil
import subprocess
import sys

REPO = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(REPO))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import corpus  # noqa: E402
import sample  # noqa: E402
from targets.ps2_ee import ee_bounds, ee_check, ee_compare, ee_image  # noqa: E402

SWAPS = {" + ": " - ", " - ": " + ", " < ": " <= ", " > ": " >= ", " <= ": " < ", " >= ": " > ", " == ": " != ",
         " != ": " == ", " & ": " | ", " | ": " & ", " ^ ": " | ", " && ": " || ", " || ": " && ", " << ": " >> ",
         " >> ": " << ", " * ": " + ", " / ": " * ", "+=": "-=", "|=": "&=", "s64": "u64", "s32": "u32", ".sw[": ".w[",
         ".sh[": ".h[", ".sb[": ".b[", ".d[0]": ".d[1]", "lo1": "lo", "hi1": "hi", ".hi": ".lo", "a.": "b.", "b.": "a."}
TOKEN = re.compile("|".join(sorted(map(re.escape, SWAPS), key=len, reverse=True)) + r"|(?<![\w.])(?:0x[0-9a-f]+|\d+)")
FILES = ("tc_int.c", "tc_fp.c", "tc_mmi.c", "tc_vu0.c", "tc_rt.c")
# The runner's own housekeeping, limits and output are not guest behaviour.
SKIP = re.compile(r"#include|exit\(|CAP|static unsigned char mem|printf|puts|^\s*/?\*|\(void\)")


def changed(token):
    if token in SWAPS:
        return SWAPS[token]
    return f"0x{int(token, 16) + 1:x}" if token.startswith("0x") else str(int(token) + 1)


def sites(text, skip=SKIP):
    """(offset, end, new text) of every token that can be made wrong."""
    at = 0
    for line in text.splitlines(True):
        if not skip.search(line):
            for m in TOKEN.finditer(line.split("/*")[0]):
                yield at + m.start(), at + m.end(), changed(m.group())
        at += len(line)


def apply(text, site):
    return text[:site[0]] + site[2] + text[site[1]:]


def shown(text, site):
    start = text.rfind("\n", 0, site[0]) + 1
    line = text[start:text.find("\n", site[1])]
    where = f"line {text.count(chr(10), 0, site[0]) + 1} col {site[0] - start}"
    return f"{where}: '{text[site[0]:site[1]]}' -> '{site[2]}' in {line.strip()[:110]}"


def runtime(cfg, args, folder):
    store = args.work/"corpus.pickle"
    if not store.is_file():
        found = corpus.prepare(48)
        store.with_suffix(f".{os.getpid()}").write_bytes(pickle.dumps(found))
        try:
            store.with_suffix(f".{os.getpid()}").replace(store)
        except PermissionError:             # another part has just written the same vectors and is reading them
            store.with_suffix(f".{os.getpid()}").unlink()
    sources, batches, names, *_ = pickle.loads(store.read_bytes())
    clean = args.work.resolve()/"clean"             # built once for all parts: do one small run before running parts together
    if not (clean/"passes").is_file():
        if any(any(errors) for errors in ee_check.run(ee_check.build(cfg, clean, sources), batches)):
            raise SystemExit("the unchanged runtime does not pass")
        (clean/"passes").write_text("")
    folder.mkdir(parents=True, exist_ok=True)
    texts = {name: (ee_check.RT/name).read_text() for name in FILES}
    every = [(name, site) for name in FILES for site in sites(texts[name])]
    rnd, env = random.Random(args.seed), ee_check.environment(cfg["vcvars"], cfg.get("vcvars_args", ""))
    chosen = rnd.sample(every, min(args.count, len(every)))[args.k::args.n]
    objects = [p.name for p in clean.glob("*.obj")]
    counts = dict(caught=0, survived=0, timeout=0, unbuildable=0)
    for name, site in chosen:
        (folder/"bad.c").write_text(apply(texts[name], site))
        (folder/"bad.rsp").write_text("bad.obj " + " ".join(f"../clean/{o}" for o in objects if o != name[:-2] + ".obj"))
        for command in (f'cl /nologo /c /TC /std:c11 /W0 /fp:strict /O1 /I"{ee_check.RT}" bad.c',
                        "link /nologo /out:bad.exe @bad.rsp"):
            proc = subprocess.run(command, shell=True, cwd=folder, env=env, capture_output=True, timeout=120)
            if proc.returncode:
                break
        if proc.returncode:
            counts["unbuildable"] += 1
            continue
        try:
            # A few vectors of each program first: most faults fall there. Only a survivor needs them all.
            wrong = any(any(any(errors) for errors in ee_check.run(folder/"bad.exe", part, limit))
                        for part, limit in (([rows[:6] for rows in batches], 40), (batches, 120)))
        except subprocess.TimeoutExpired:   # a hang, or a busy machine: counted apart
            counts["timeout"] += 1
            print(f"  TIMEOUT {name} {shown(texts[name], site)}", flush=True)
            continue
        except (subprocess.SubprocessError, StopIteration, ValueError):
            wrong = True                    # crashed or stopped: also a rejection
        counts["caught" if wrong else "survived"] += 1
        if not wrong:
            print(f"  SURVIVED {name} {shown(texts[name], site)}", flush=True)
    print(f"runtime part {args.part}: {len(chosen)} of {len(every)} places, {counts}")


BLOCK = re.compile(r"^L([0-9a-f]+): \{\n(.*?)^\}", re.M | re.S)
SAME = re.compile(r"s64\)\(int32_t\)| [+-] 0x0ull")      # a wider cast of a signed word, or an offset of zero: no fault
FRAME = re.compile(r"c->budget|c->fault\) return|goto|case |default:|switch|^void|return;$")


def faults(source, visited, rnd):
    """Three wrong versions of a function: tokens, dropped statements and turned branches in blocks that were run."""
    found = []
    for m in BLOCK.finditer(source):
        if int(m.group(1), 16) not in visited:
            continue
        found += [(m.start(2) + a, m.start(2) + b, new) for a, b, new in sites(m.group(2), FRAME)
                  if not SAME.match(m.group(2), a)]
        for line in re.finditer(r"^    (?:c->|wrq?\(|ee_|vu_|tc_).*;\n", m.group(2), re.M):
            if not FRAME.search(line.group()):
                found.append((m.start(2) + line.start(), m.start(2) + line.end(), ""))
        for line in re.finditer(r"if \(taken\)", m.group(2)):
            found += [(m.start(2) + line.start(), m.start(2) + line.end(), "if (!taken)")]*3
    return rnd.sample(found, min(3, len(found)))


def results(exe, batches):
    """ee_check.run, but a program that brings the runner down is judged alone: that is a rejection too."""
    try:
        return ee_check.run(exe, batches, 120)
    except (subprocess.SubprocessError, StopIteration, ValueError) as error:
        if sum(map(bool, batches)) == 1:
            why = "timeout" if isinstance(error, subprocess.TimeoutExpired) else "stopped the runner"
            return [[why] if rows else [] for rows in batches]
        half = [k for k, rows in enumerate(batches) if rows][:sum(map(bool, batches)) // 2]
        parts = [results(exe, [rows if (k in half) == first else [] for k, rows in enumerate(batches)])
                 for first in (True, False)]
        return [a or b for a, b in zip(*parts)]


def translated(cfg, args, folder):
    image = ee_image.load(args.program)
    functions = sorted({(a, n) for a, n, _ in image.symbols})
    if args.entries:
        functions = [(a, e - a) for a, e, _, name in ee_bounds.read_entries(args.entries) if not name]
    chosen = sample.spread([f for f in functions if f[1] >= 8], args.count, args.seed)[args.k::args.n]
    gp, jobs = ee_compare.find_gp(image), []
    for start, size in chosen:
        row, source, rows = sample.prepare(image, start, size, gp)
        if not source:
            continue
        _, visited, _ = ee_compare.suite(image, start, start + size, start*1000003, row["vectors"], gp)
        rnd = random.Random(args.seed*1000003 + start)
        jobs += [(source, site, rows) for site in faults(source, visited, rnd)]
    counts = dict(caught=0, survived=0, timeout=0, unbuildable=0)
    while jobs:
        part, jobs = jobs[:80], jobs[80:]
        try:
            exe = ee_check.build(cfg, folder, [apply(s, site) for s, site, _ in part])
        except ValueError as error:
            bad = {int(k) for k in re.findall(r"^guest(\d+)\.c\(\d+\)", str(error), re.M)}
            if not bad:
                raise
            counts["unbuildable"] += len(bad)
            jobs = [j for k, j in enumerate(part) if k not in bad] + jobs
            continue
        for (source, site, _), errors in zip(part, results(exe, [rows for *_, rows in part])):
            verdict = "timeout" if errors == ["timeout"] else "caught" if any(errors) else "survived"
            counts[verdict] += 1
            if verdict != "caught":
                print(f"  {verdict.upper()} {re.search('fn_[0-9a-f]+', source).group()} {shown(source, site)}", flush=True)
    print(f"translated {args.program.name} part {args.part}: {len(chosen)} functions, {counts}")


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("what", choices=("runtime", "translated"))
    p.add_argument("program", type=Path, nargs="?")
    p.add_argument("--entries", type=Path)
    p.add_argument("--count", type=int, default=200)
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--part", default="0/1")
    p.add_argument("--work", type=Path, required=True)
    args = p.parse_args()
    args.k, args.n = map(int, args.part.split("/"))
    args.work.mkdir(parents=True, exist_ok=True)
    folder = (args.work/f"{args.what}{args.k}-{os.getpid()}").resolve()
    cfg = json.loads((REPO/"config.local.json").read_text())
    (runtime if args.what == "runtime" else translated)(cfg, args, folder)
    shutil.rmtree(folder, ignore_errors=True)


if __name__ == "__main__":
    main()
