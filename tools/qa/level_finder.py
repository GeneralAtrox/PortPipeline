"""level_finder.py: decide how each level of a game is forced for a level sweep, and write the sweep's manifest.

"level_force" in tests/qa_scenes/<slug>.json comes first:
  {"scene": "arena", "frame": 2600,          the scene that loads a level (default: the first with "world")
   "mode": "vfs" | "ram",
   "vfs": ["dir/first.dat=dir/{stem}.dat"],  port --qa-vfs rules, filled for each level
   "ram": ["ADDR=u8:{index}@100:900"],       port --qa-ram rules (port/base/qa_force.h)
   "count": 12, "first_index": 0,            or "levels": [{"id", "label", "index", "source_asset", "vfs", "ram"}]
   "probe": {"inputs": [a, b], "frame": V, "range": "ADDR:SIZE"}}   find where the level number lives
Without it a file swap is tried: one group of level files whose members are not named after their file (or files
numbered stage1, stage2 ...). The scene is run once traced, each level's swap is built from what it opened, and the
first swaps must change the picture. Anything else is left as "needs_level_force", with the reason.

usage: py -3.12 tools/qa/level_finder.py <slug> [--census <level_census.py report>] [--out <manifest>] [--timeout S]

Nearest existing: tools/qa/level_census.py - finds level files on the disc, without tying them to what the port
opens or to a way of forcing each.
"""
import argparse
import json
from pathlib import Path, PurePosixPath
import re
import sys
import uuid

import numpy as np

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
for entry in (str(HERE), str(ROOT)):
    if entry not in sys.path:
        sys.path.insert(0, entry)
import level_census
from port.tools import motion_check
from tools import qa_gates, qa_sweep

CONSOLES = {"dreamcast": "dc", "gamecube": "gc", "saturn": "sat", "xbox": "xbox", "xbox360": "x360", "n64": "n64"}
STAGE = re.compile(r"^(st|stage|lv|level|area|mission|round|act)[_-]?(\d+)$")
DISTINCT = 1.5  # mean luma difference (0-255) under which two pictures show the same thing
WORK = ROOT / ".work/level_sweep"


def thumb(path):
    """A picture's luma at 64 x 40: what two runs are compared by."""
    image = np.asarray(motion_check.load(path), dtype=np.float32)
    luma = image[..., :3] @ np.float32([0.299, 0.587, 0.114])
    h, w = luma.shape
    return luma[: h // 40 * 40, : w // 64 * 64].reshape(40, h // 40, 64, w // 64).mean(axis=(1, 3))


def differ(a, b):
    return float(np.mean(np.abs(a - b)))


def scene_of(game, name=None, frame=None):
    scenes = game["scenes"]
    if name:
        scene = next(s for s in scenes if s["id"] == name)
    else:
        scene = next((s for s in scenes if s.get("world")), scenes[-1])
    if frame and frame != scene["frame"]:
        scene = {k: v for k, v in scene.items() if k != "vblank"}
        scene["frame"] = frame
    return scene


def rule_args(folder, level):
    """The port options that force a level, its rules written to files in folder."""
    args = []
    for kind in ("vfs", "ram"):
        rules = level[f"{kind}_rules"]
        if rules:
            folder.mkdir(parents=True, exist_ok=True)
            path = folder / f"{kind}.txt"
            path.write_text("\n".join(rules) + "\n", encoding="utf-8")
            args += [f"--qa-{kind}", f"@{path}"]
    return args


def run(game, scene, paths, work, extra, timeout):
    """One headless capture with extra port options: the picture at the scene's frame."""
    folder = work / uuid.uuid4().hex[:8]
    folder.mkdir(parents=True)
    runner = qa_sweep.Runner(game, scene, paths, folder, timeout, extra)
    runner.run("capture")
    return qa_gates.frames(runner, "capture")[runner.frame - runner.first]


def level(index, name, asset="", vfs=(), ram=(), geometry=None, label=None):
    return dict(id=name, index=index, label=label or name, source_asset=asset, vfs_rules=list(vfs),
                ram_rules=list(ram), geometry=geometry, emu_compare=None)


def disc_index(source, console):
    """{lower-case path: path} of every file on the disc."""
    return {name.replace("\\", "/").lower(): name
            for name, _, _ in level_census.disc_files(Path(source), console)}


def stage_series(index):
    """File families numbered like stages, longest first: a run of at least three consecutive numbers."""
    groups = {}
    for low, name in index.items():
        path = PurePosixPath(low)
        match = STAGE.match(path.stem)
        if match:
            groups.setdefault((str(path.parent), path.suffix, match[1]), {})[int(match[2])] = name
    series = []
    for numbered in groups.values():
        numbers = sorted(numbered)
        if any(c - a == 2 for a, c in zip(numbers, numbers[2:])):
            series.append([numbered[n] for n in numbers])
    return sorted(series, key=len, reverse=True)


def candidates(report, index):
    """The files a swap can cycle through, or why there are none."""
    if report["levels"] <= 2:  # a 2D game has no vertices to count: its stages are numbered files
        series = stage_series(index)
        if series:
            return [dict(path=p, geometry=None) for p in series[0]], ""
    if len(report["clusters"]) != 1:
        return [], f'{len(report["clusters"])} groups of level files: say which in "level_force"'
    group = report["clusters"][0]
    if group["stem_bound_members"]:
        return [], "archive members are named after their level: a file swap misses them, force it in memory"
    return [dict(path=m["path"], geometry=[m["vertices"], m["spans"]], companions=m.get("companions", []),
                 content=m.get("copy_of", m["path"])) for m in group["members"]], ""


def swap_rules(base, other, opened, index):
    """The redirects that turn level file base into other, with the opened files named after base."""
    old, new = PurePosixPath(base.lower()).stem, PurePosixPath(other.lower()).stem
    rules = [f"{base}={other}"]
    for name in opened:
        path = PurePosixPath(name)
        if name == base.lower() or old not in path.name:
            continue
        twin = "/".join([new if part == old else part for part in path.parts[:-1]] + [path.name.replace(old, new)])
        rules.append(f"{index.get(name, name)}={index.get(twin, '-')}")
    return rules


def auto_swap(game, scene, paths, work, timeout, report, index):
    """(levels, "") for a swap that changes the picture, else ([], why)."""
    members, why = candidates(report, index)
    if len(members) < 2:
        return [], why or "fewer than two level files: the levels are inside one"
    log = work / "baseline_trace.txt"
    log.parent.mkdir(parents=True, exist_ok=True)
    first = thumb(run(game, scene, paths, work, ["--qa-vfs-trace", log], timeout))
    opened = [line[5:].strip().lower() for line in log.read_text(encoding="utf-8", errors="replace").splitlines()
              if line.startswith("open ")]
    by_name = {m["path"].lower(): m for m in members}
    base = next((by_name[n] for n in opened if n in by_name), None)
    if not base:
        return [], f'scene "{scene["id"]}" opened none of the level files: name a scene that loads one'
    named = list(dict.fromkeys(opened + [c.lower() for c in base.get("companions", [])]))
    levels, trials = [], []
    for m in [base] + [m for m in members if m is not base]:
        rules = [] if m is base else swap_rules(base["path"], m["path"], named, index)
        levels.append(level(len(levels), PurePosixPath(m["path"]).stem, m["path"], rules, geometry=m["geometry"]))
        if m.get("content", m["path"]) != base.get("content", base["path"]):  # a copy of base shows the same
            trials.append(levels[-1])
    if not trials:
        return [], "every level file is a copy of the one the scene loads"
    for trial in trials[:2]:
        try:
            picture = run(game, scene, paths, work, rule_args(work / f'rules-{trial["index"]}', trial), timeout)
        except (ValueError, TimeoutError, OSError) as e:
            return [], f'{trial["source_asset"]} in place of {base["path"]} does not run: {e}'
        if differ(first, thumb(picture)) < DISTINCT:
            return [], f'{trial["source_asset"]} in place of {base["path"]} shows the same picture'
    return levels, ""


def forced_levels(force, report, index):
    """The levels of "level_force": its roster, count of them, or one for each level file."""
    roster = force.get("levels") or [{} for _ in range(force.get("count", 0))]
    if not roster:
        roster = [dict(source_asset=m["path"]) for m in candidates(report, index)[0]]
    geometry = {m["path"].lower(): [m["vertices"], m["spans"]] for c in report["clusters"] for m in c["members"]}
    levels = []
    for i, entry in enumerate(roster):
        asset = entry.get("source_asset", "")
        number = entry.get("index", force.get("first_index", 0) + i)
        stem = PurePosixPath(asset).stem
        name = entry.get("id") or stem or f"level{number:02}"
        values = dict(index=number, id=name, stem=stem, path=asset)
        vfs, ram = ([rule.format(**values) for rule in entry.get(kind, force.get(kind, []))]
                    for kind in ("vfs", "ram"))
        levels.append(level(number, name, asset, vfs, ram, geometry.get(asset.lower()), entry.get("label")))
        levels[-1].update({key: entry[key] for key in ("chapter", "mission") if key in entry})
    return levels


def probe(game, force, paths, work, timeout):
    """Small numbers that one way into the game repeats and another changes: where the level number may live."""
    spec, dumps = force["probe"], []
    start, size = spec["range"].split(":")
    base = scene_of(game, force.get("scene"), spec["frame"])
    base = {k: v for k, v in base.items() if k not in ("replay", "state", "vblank")}
    work.mkdir(parents=True, exist_ok=True)
    for i, inputs in enumerate((spec["inputs"][0], spec["inputs"][0], spec["inputs"][1])):
        dump = work / f"ram{i}.bin"
        dump.unlink(missing_ok=True)
        run(game, dict(base, input=inputs), paths, work,
            ["--qa-ram-dump", f"{dump}@{spec['frame']}:{start}:{size}"], timeout)
        dumps.append(np.fromfile(dump, np.uint8))
        dump.unlink()
    first, again, second = dumps
    hits = np.flatnonzero((first == again) & (first != second) & (first < 64) & (second < 64))
    return [dict(address=f"{int(start, 16) + int(k):x}", first=int(first[k]), second=int(second[k]))
            for k in hits[:200]]


def build(slug, census=None, work=None, timeout=240):
    game = json.loads((ROOT / "tests/qa_scenes" / f"{slug}.json").read_text(encoding="utf-8"))
    console, paths = CONSOLES[game["console"]], qa_sweep.resolve(game)
    work = work or WORK / slug / "find"
    report = (json.loads(Path(census).read_text(encoding="utf-8")) if census
              else level_census.census(paths["source"], console))
    index = disc_index(paths["source"], console)
    force = game.get("level_force")
    scene = scene_of(game, force and force.get("scene"), force and force.get("frame"))
    manifest = dict(game=slug, console=game["console"], base_scene=scene["id"], capture_frame=scene["frame"],
                    mode=None, status="needs_level_force", reason="", census_levels=report["levels"], levels=[])
    if force:
        if "probe" in force:
            manifest["probe_candidates"] = probe(game, force, paths, work, timeout)
        levels = forced_levels(force, report, index)
        if not any(x["vfs_rules"] or x["ram_rules"] for x in levels):
            return dict(manifest, reason='"level_force" gives no rules for its levels yet')
    else:
        levels, why = auto_swap(game, scene, paths, work, timeout, report, index)
        if why:
            return dict(manifest, reason=why)
    mode = (force or {}).get("mode") or ("ram" if any(x["ram_rules"] for x in levels) else "vfs")
    return dict(manifest, mode=mode, status="ready", levels=levels)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("slug", help="tests/qa_scenes/<slug>.json")
    parser.add_argument("--census", type=Path, help="a level_census.py --out report (default: run it now)")
    parser.add_argument("--out", type=Path, help="default .work/level_sweep/<slug>_levels.json")
    parser.add_argument("--work", type=Path, help="where the trial runs go")
    parser.add_argument("--timeout", type=int, default=240, help="seconds per run")
    args = parser.parse_args(argv)
    manifest = build(args.slug, args.census, args.work and args.work.resolve(), args.timeout)
    out = args.out or WORK / f"{args.slug}_levels.json"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(manifest, indent=1), encoding="utf-8")
    print(f'{args.slug}: {manifest["status"]}, {len(manifest["levels"])} levels, mode {manifest["mode"]}'
          + (f' ({manifest["reason"]})' if manifest["reason"] else ""))
    print(out)
    return 0 if manifest["status"] == "ready" else 2


if __name__ == "__main__":
    sys.exit(main())
