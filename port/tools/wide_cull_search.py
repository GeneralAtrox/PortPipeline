"""Names the game functions that cull against the old 4:3 view, with no one reading code (cull check, docs/CULL_CHECK.md).

  wide_cull_search.py --qa GAME --game-json PATH [--viewport ADDR] --gen-dir DIR --out DIR [--c-dir DIR...]

A game that culls against its own screen rectangle reads that rectangle from memory (game.json wide_cull's viewport:
four floats W, H, X, Y at one guest address). With no address given it is found: one run of any build of the game
(--probe-exe, default --exe) dumps guest RAM in play (--dump-ram), and every address the translated C names whose four
floats read as a 4:3 screen rectangle (W/H = 4/3, X, Y its centre or 0, 0) is a viewport; the one most functions name is used.
So:
  1. candidates: every translated function whose C names one of the viewport's four words (the literal, as a virtual
     or a physical address), plus the entries 2 to 8 bytes before one (an SH-4 function entered early falls into it),
     out of the functions a build of the game declares (GEN/dispatch_*.c); those game.json wraps or replaces are left
     out;
  2. one build of a copy of the game's port folder (never the game's own) with all of them in wide_cull and
     "search": true, so each wrapper has its own switch (--wide-cull-only, base/present_wide.c);
  3. the QA scene, run as cull_check.py runs it: once with the 4:3 cull kept (--wide-check-cull-off), once with every
     candidate widened, once per candidate alone; each against the first by the oracle (wide_cull_check.py): objects
     drawn when widened and missing at 4:3, wholly in a side strip;
  4. ranked by those objects; a candidate that also moves what is drawn inside the 4:3 view changes the picture, not
     the cull, and is set aside. Entries 8 bytes or less apart are one function's and go as a group.
     The groups with strip objects are run together, then each group is left out once: a group whose absence loses
     under 5% of the objects adds nothing and is dropped. What is left is the answer.
Writes OUT/search.json (cull_check.py puts the chosen functions in its verdict line) and prints the ranking.
Dreamcast builds (port/tools/build.py) only: the Saturn's cull window is SGL's (sat_wide.c), already known.

Nearest existing: port/tools/wide_cull.py - writes the wrappers for a known list; it does not find the list.
"""
import argparse
import json
import re
import struct
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import cull_check as C  # noqa: E402
import wide_cull_check as W  # noqa: E402


def candidates(vp, dirs, gen_dir, exclude):
    words = [vp + 4 * k for k in range(4)]
    pat = re.compile("|".join(f"0x{a:08x}|0x{a & 0x1fffffff:08x}" for a in words), re.I)
    found = set()
    for d in dirs:
        for f in Path(d).rglob("*.c"):
            if re.fullmatch(r"[0-9a-fA-F]{8}", f.stem) and pat.search(f.read_text(encoding="utf-8", errors="replace")):
                found.add(f.stem.lower())
    declared = set()
    for f in Path(gen_dir).glob("dispatch_*.c"):
        declared |= {m.lower() for m in re.findall(r"\{0x([0-9a-fA-F]{8})u,", f.read_text(encoding="utf-8", errors="replace"))}
    early = {d for d in declared for c in found if 0 < int(c, 16) - int(d, 16) <= 8}
    keep = sorted(c for c in (found | early) - exclude if c in declared)
    return keep, sorted(found), sorted(early)


def find_viewport(r, out, dirs, stop, timeout):
    """The guest address of a W, H, X, Y screen rectangle the translated C names, read from a RAM dump in play."""
    d = out / "probe"
    frames = ",".join(str(f) for f in (600, 1200, 1800, 2400))
    C.run(r, d, stop, ["--dump-frames", frames, "--dump-ram", "1", "--dump-dir", str(d / "ram")], timeout)
    rams = sorted((d / "ram").glob("*.ram"))
    if not rams:
        return None, {}
    ram = rams[-1].read_bytes()
    named = {}
    for dd in dirs:
        for f in Path(dd).rglob("*.c"):
            if re.fullmatch(r"[0-9a-fA-F]{8}", f.stem):
                for m in set(re.findall(r"0x(?:8c|0c|ac)([0-9a-fA-F]{6})", f.read_text(encoding="utf-8", errors="replace"))):
                    named[int(m, 16)] = named.get(int(m, 16), 0) + 1
    hits = {}
    for off, n in named.items():
        if off % 4 or off + 16 > len(ram):
            continue
        w, h, x, y = struct.unpack_from("<4f", ram, off)
        if 256 <= w <= 1280 and 192 <= h <= 960 and abs(w / h - 4 / 3) < 0.02 and (x, y) in ((w / 2, h / 2), (0.0, 0.0)):
            hits[0x8c000000 + off] = n
    for f in rams:
        f.unlink()
    best = max(hits, key=hits.get) if hits else None
    return best, {f"{k:08x}": v for k, v in hits.items()}


def copy_port(game_json, out):
    src = Path(game_json).resolve().parent
    dst = out / "port"
    shutil.copytree(src, dst, ignore=shutil.ignore_patterns("build", ".work"), dirs_exist_ok=True)
    text = (dst / "game.json").read_text(encoding="utf-8").replace('"../', '"' + src.parent.as_posix() + "/")
    return dst, json.loads(text)


def calls(folder):
    log = folder / "run.log"
    got = re.findall(r"wide-cull: ([0-9a-f]{8}) widened (\d+) call", log.read_text(encoding="utf-8", errors="replace")) \
        if log.is_file() else []
    return {a: int(n) for a, n in got}


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--qa", required=True)
    p.add_argument("--scene")
    p.add_argument("--game-json", required=True)
    p.add_argument("--viewport", help="the W,H,X,Y floats' guest address (default: game.json wide_cull's)")
    p.add_argument("--c-dir", action="append", help="translated C to search (default: the decomp's translated_port)")
    p.add_argument("--gen-dir", required=True, help="a build's _gen folder of the game (its dispatch tables)")
    p.add_argument("--out", required=True)
    p.add_argument("--stop-at", type=int)
    p.add_argument("--replay", help="a recording (.ptrec) instead of the QA scene's input (give --stop-at)")
    p.add_argument("--exe", help="a search build already made (skips the build)")
    p.add_argument("--probe-exe", help="any build of the game, for finding the viewport (default --exe)")
    p.add_argument("--timeout", type=int, default=600)
    a = p.parse_args()
    out = Path(a.out).resolve()
    out.mkdir(parents=True, exist_ok=True)
    cfg = json.loads(Path(a.game_json).read_text(encoding="utf-8"))
    vp = int(a.viewport or "0", 16)
    root = Path(a.game_json).resolve().parent
    dirs = a.c_dir or [(root / cfg["decomp"]).resolve() / "translated_port"]
    if not vp:
        probe = a.probe_exe or a.exe
        if not probe:
            sys.exit("no --viewport: give --probe-exe (any build of the game) to find it")
        pr, _, _ = C.runner(a.qa, a.scene, out / "probe_tmp", probe)
        found, hits = find_viewport(pr, out, dirs, a.stop_at, a.timeout)
        print(f"viewport search: {len(hits)} 4:3 screen rectangle(s) named in the C: {hits}")
        if not found:
            sys.exit("no viewport found: give --viewport")
        vp = found
    exclude = {k.lower() for k in list(cfg.get("wrap", {})) + list(cfg.get("hardware", {}))}
    cands, direct, early = candidates(vp, dirs, a.gen_dir, exclude)
    print(f"viewport {vp:08x}: {len(direct)} function(s) name it, {len(early)} early entr(y/ies); {len(cands)} candidates")
    if not cands:
        sys.exit("no candidates")
    exe = Path(a.exe) if a.exe else None
    if not exe:
        port, new = copy_port(a.game_json, out)
        new["wide_cull"] = {**{k: v for k, v in (new.get("wide_cull") or {}).items() if k == "sdk"}, "viewport": f"{vp:08x}", "functions": cands, "search": True}
        (port / "game.json").write_text(json.dumps(new, indent=1), encoding="utf-8")
        cmd = [sys.executable, str(HERE / "build.py"), "--game", str(port), "--engine", "--build-dir", "search",
               "--no-build-gc", "--jobs", "12"]
        with open(out / "build.log", "w") as log:
            b = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, timeout=2400)
        exe = port / "build" / "search" / "port.exe"
        if b.returncode or not exe.is_file():
            sys.exit(f"search build failed ({b.returncode}): see {out / 'build.log'}")
    r, game, scene = C.runner(a.qa, a.scene, out / "runs", exe)
    r.replay = a.replay

    def go(name, extra):
        res = C.run(r, out / "runs" / name, a.stop_at, extra, a.timeout)
        if not res["objects"]:
            sys.exit(f"run {name}: no objects (exit {res['exit']})")

    go("off", ["--wide-check-cull-off"])
    e = W.edge_of(out / "runs" / "off")

    def judge(name, only):
        go(name, ["--wide-cull-only", only] if only is not None else [])
        st, _, _ = W.oracle(out / "runs" / "off", out / "runs" / name, e, game["title"])
        st["calls"] = calls(out / "runs" / name)
        (out / "runs" / name / "objects.bin").unlink(missing_ok=True)
        return st

    every = judge("all", None)
    rows = []
    for fn in cands:
        st = judge(fn, fn)
        rows.append(dict(fn=fn, strip=st["missing_strip"], inside=st["missing_inside"], frames=st["frames_with_strip_miss"],
                         calls=st["calls"].get(fn, 0)))
        print(f"  {fn}: {st['missing_strip']} strip object(s) over {st['frames_with_strip_miss']} frame(s), "
              f"{st['missing_inside']} inside, {rows[-1]['calls']} widened call(s)")
    limit = max(100, 2 * every["missing_inside"])
    groups = []  # entries of one function (8 bytes or less apart, an SH-4 early entry) go as one group
    for x in sorted((x for x in rows if x["strip"] > 0 and x["inside"] <= limit), key=lambda x: int(x["fn"], 16)):
        if groups and int(x["fn"], 16) - int(groups[-1][-1]["fn"], 16) <= 8:
            groups[-1].append(x)
        else:
            groups.append([x])
    groups.sort(key=lambda g: -max(x["strip"] for x in g))
    names = lambda gs: ",".join(x["fn"] for g in gs for x in g)  # noqa: E731
    together = judge("together", names(groups)) if groups else None
    for k, g in enumerate(list(groups)):
        if len(groups) < 2:
            break
        rest = [h for h in groups if h is not g]
        st = judge(f"without_{g[0]['fn']}", names(rest))
        print(f"  without {names([g])}: {st['missing_strip']} of {together['missing_strip']}")
        if st["missing_strip"] >= 0.95 * together["missing_strip"]:
            groups = rest
    chosen = [x for g in groups for x in g]
    together = judge("chosen", names(groups)) if groups else None
    res = dict(viewport=f"{vp:08x}", qa=a.qa, scene=scene["id"], exe=str(exe), candidates=rows, direct=direct,
               early=early, all=dict(strip=every["missing_strip"], inside=every["missing_inside"]), chosen=chosen,
               together=dict(strip=together["missing_strip"], inside=together["missing_inside"]) if together else None)
    (out / "search.json").write_text(json.dumps(res, indent=1), encoding="utf-8")
    (out / "runs" / "off" / "objects.bin").unlink(missing_ok=True)
    print(f"all {len(cands)} widened: {every['missing_strip']} strip objects; chosen "
          f"{', '.join(x['fn'] for x in chosen) or 'none'}: {res['together']['strip'] if together else 0}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
