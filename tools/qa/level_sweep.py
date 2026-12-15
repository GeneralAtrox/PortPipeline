"""level_sweep.py: load every level of a level_finder.py manifest headless and gate each one.

Gates: the run reaches the frame; the picture is not black or flat; no A/B/A flicker; audio neither silent nor
clipping; with --wide both wings are drawn; DUPLICATE_LOAD when a level shows what the first one shows and its
geometry differs (the forcing did not take; levels with the first one's geometry are its variants, such as modes).
Emulator comparison: --emu-dir DIR (DIR/<level id>.png; two folders vote, tools/qa/dual_oracle.py), or
--emu-cmd "... {id} {frame} {out} {vfs} {ram}", run for the first and the middle level to write the PNG {out}
(FlycastRedux, xemu and the like, which the command must keep off the desktop).

usage: py -3.12 tools/qa/level_sweep.py <slug> [--manifest FILE] [--out DIR] [--only ID] [--wide]
       [--emu-dir DIR] [--emu-cmd CMD] [--timeout S]

Nearest existing: tools/qa_sweep.py - runs a game's named scenes; this runs one scene once for each forced level
with the same Runner.
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import uuid

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import level_finder
from port.tools import audio_oracle, motion_check
from tools import qa_gates, qa_sweep

ROOT = level_finder.ROOT
FLAT = 6.0        # luma standard deviation (0-255) under which a picture is black or one colour
SILENT_DBFS = -55.0
CLIPPED_PCT = 1.0


def gates(runner, picture, wide):
    """(issues, metrics) of one level's run."""
    image = np.asarray(motion_check.load(picture), dtype=np.float32)
    metrics = dict(luma_std=float((image[..., :3] @ np.float32([0.299, 0.587, 0.114])).std()))
    issues = ["BLACK_OR_FLAT"] if metrics["luma_std"] < FLAT else []
    flicker = qa_gates.flicker(runner)
    metrics.update(flicker["metrics"])
    if flicker["status"] == "FAIL":
        issues.append("FLICKER")
    try:
        sound = audio_oracle.levels(audio_oracle.load(runner.out / "capture" / runner.audio))
        metrics.update(rms_dbfs=sound["rms_dbfs"], ceiling_hit_pct=sound["ceiling_hit_pct"])
        if sound["rms_dbfs"] < SILENT_DBFS:
            issues.append("SILENT")
        if sound["ceiling_hit_pct"] > CLIPPED_PCT:
            issues.append("CLIPPING")
    except (OSError, ValueError):
        issues.append("NO_AUDIO")
    if wide:
        wings = qa_gates.wings(runner)
        metrics.update(wings.get("metrics", {}))
        if wings["status"] == "FAIL":
            issues.append("WINGS")
    return issues, metrics


def compare(args, level, picture, folder, sample, frame):
    """The level's picture against the emulators' (None: there is none for it)."""
    refs = [directory / f'{level["id"]}.png' for directory in args.emu_dir]
    if args.emu_cmd and sample:
        out = folder / "emulator.png"
        command = args.emu_cmd.format(id=level["id"], frame=frame, out=out, vfs=folder / "vfs.txt",
                                      ram=folder / "ram.txt")
        subprocess.run(command, cwd=folder, timeout=args.timeout, check=True,
                       creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        refs.append(out)
    refs = [r for r in refs if r.is_file()]
    if not refs:
        return None
    from tools.qa import dual_oracle  # it loads the N64 oracle's modules: only when there is a picture to compare
    if len(refs) > 1:
        vote = dual_oracle.classify(picture, refs[0], refs[1], "visual")
        return dict(status=vote["status"], notes=vote["notes"])
    agree, metrics = dual_oracle.frames_agree(picture, refs[0], dual_oracle.VISUAL)
    return dict(status="PASS" if agree else "MISMATCH", metrics=metrics)


def sweep(args, manifest, game, paths):
    scene = level_finder.scene_of(game, manifest["base_scene"], manifest["capture_frame"])
    chosen = [x for x in manifest["levels"] if not args.only or x["id"] in args.only]
    rows, first = [], None
    for n, level in enumerate(chosen):
        folder = args.out / f'{level["id"]}-{uuid.uuid4().hex[:6]}'
        folder.mkdir(parents=True)
        row = dict(id=level["id"], index=level["index"], source_asset=level["source_asset"], issues=[], metrics={})
        try:
            runner = qa_sweep.Runner(game, scene, paths, folder, args.timeout, level_finder.rule_args(folder, level))
            runner.run("capture")
            picture = qa_gates.frames(runner, "capture")[runner.frame - runner.first]
            row["picture"] = picture.relative_to(args.out).as_posix()
            row["issues"], row["metrics"] = gates(runner, picture, args.wide)
            seen = level_finder.thumb(picture)
            if first is None:
                first = level, seen
            elif level_finder.differ(first[1], seen) < level_finder.DISTINCT:
                if level["geometry"] and level["geometry"] == first[0]["geometry"]:
                    row["variant_of"] = first[0]["id"]
                else:
                    row["issues"].append("DUPLICATE_LOAD")
            emulator = compare(args, level, picture, folder, n in (0, len(chosen) // 2), scene["frame"])
            if emulator:
                row["emulator"] = emulator
                if emulator["status"] != "PASS":
                    row["issues"].append("EMULATOR_" + emulator["status"])
        except TimeoutError as e:
            row["issues"].append("TIMEOUT")
            row["error"] = str(e)
        except (ValueError, OSError, subprocess.SubprocessError) as e:
            row["issues"].append("CRASH_OR_NO_CAPTURE")
            row["error"] = str(e)
        row["status"] = "FAIL" if row["issues"] else "PASS"
        rows.append(row)
        print(row["id"], row["status"], " ".join(row["issues"]), flush=True)
        write(args.out, manifest, rows)
    return rows


def write(out, manifest, rows):
    (out / "level_sweep.json").write_text(json.dumps(dict(game=manifest["game"], mode=manifest["mode"],
                                                          levels=rows), indent=1), encoding="utf-8")
    passed = sum(r["status"] == "PASS" for r in rows)
    lines = [f'# Level sweep: {manifest["game"]}', "",
             f'{passed} of {len(rows)} levels pass; forcing: {manifest["mode"]}, scene {manifest["base_scene"]}.', "",
             "| Level | File | Result | Issues | Picture |", "|---|---|---|---|---|"]
    for r in rows:
        issues = ", ".join(r["issues"]) or (f'variant of {r["variant_of"]}' if "variant_of" in r else "")
        picture = f'[frame]({r["picture"]})' if "picture" in r else ""
        lines.append(f'| {r["id"]} | {r["source_asset"]} | {r["status"]} | {issues} | {picture} |')
    (out / "LEVEL_SWEEP.md").write_text("\n".join(lines) + "\n", encoding="utf-8")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("slug", help="tests/qa_scenes/<slug>.json")
    parser.add_argument("--manifest", type=Path, help="default .work/level_sweep/<slug>_levels.json")
    parser.add_argument("--out", type=Path, help="default .work/level_sweep/<slug>/sweep")
    parser.add_argument("--only", action="append", help="a level id (may repeat)")
    parser.add_argument("--wide", action="store_true", help="also run each level wide and check the wings")
    parser.add_argument("--emu-dir", action="append", type=Path, default=[])
    parser.add_argument("--emu-cmd")
    parser.add_argument("--timeout", type=int, default=240, help="seconds per run")
    args = parser.parse_args(argv)
    manifest = args.manifest or level_finder.WORK / f"{args.slug}_levels.json"
    manifest = json.loads(manifest.read_text(encoding="utf-8"))
    if manifest["status"] != "ready":
        parser.error(f'the manifest is not ready: {manifest["reason"]}')
    args.out = (args.out or level_finder.WORK / args.slug / "sweep").resolve()
    args.out.mkdir(parents=True, exist_ok=True)
    game = json.loads((ROOT / "tests/qa_scenes" / f"{args.slug}.json").read_text(encoding="utf-8"))
    rows = sweep(args, manifest, game, qa_sweep.resolve(game))
    if not rows:
        parser.error("no matching levels")
    print(args.out / "LEVEL_SWEEP.md")
    return int(any(r["status"] == "FAIL" for r in rows))


if __name__ == "__main__":
    sys.exit(main())
