"""level_sweep.py: load every level of a level_finder.py manifest headless and gate each one.

Gates: the run reaches the frame; the picture is not black or flat; no A/B/A flicker; audio neither silent nor
clipping; with --wide both wings are drawn; DUPLICATE_LOAD when a level shows what the first one shows and its
geometry differs (the forcing did not take; levels with the first one's geometry are its variants, such as modes).
Emulator comparison: --emu-dir DIR (DIR/<level id>.png; two folders vote, tools/qa/dual_oracle.py), or
--emu-cmd "... {id} {frame} {out} {vfs} {ram}", run for the first and the middle level to write the PNG {out}
(FlycastRedux, xemu and the like, which the command must keep off the desktop).

usage: py -3.12 tools/qa/level_sweep.py <slug> [--manifest FILE] [--out DIR] [--only ID] [--wide]
       [--emu-dir DIR] [--emu-cmd CMD] [--timeout S]
       [--save-checkpoints] [--ref-compare off|sample|all] [--triage-on-flag passes,rdc]

Set reference options in the manifest or per level, e.g. "reference": {"xemu":
{"vm": "C:/qa/vm", "snapshot": "pre", "start_frame": 700}}. Without a
start_frame the snapshot must already be at the requested frame.

Nearest existing: tools/qa_sweep.py - runs a game's named scenes; this runs one scene once for each forced level
with the same Runner.
"""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys
import uuid

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import level_finder
from port.tools import audio_oracle, motion_check
from tools import qa_gates, qa_sweep
from tools.qa import level_collage, rdc_inspect, ref_backends, ref_compare, sweep_options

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
        return dict(status=vote["status"], notes=vote["notes"], reference=str(refs[0]))
    agree, metrics = dual_oracle.frames_agree(picture, refs[0], dual_oracle.VISUAL)
    return dict(status="PASS" if agree else "MISMATCH", metrics=metrics, reference=str(refs[0]))


def bundle(runner, manifest, level, checkpoint, row):
    capture = runner.out / "capture"
    scene, game = runner.scene, runner.game
    frame = runner.frame
    state, rec, pack = checkpoint/"slot1.state", checkpoint/"session.ptrec", checkpoint/"gpupack"
    slot = capture/"states/slot1.state"
    if slot.is_file():
        shutil.move(slot, state)
    recording = next((capture/"scene").glob("*.ptrec"), None)
    if recording:
        shutil.move(recording, rec)
    elif scene.get("replay"):
        shutil.copyfile(ROOT/scene["replay"], rec)
    console = ref_backends.CONSOLES.get(runner.console, runner.console)
    missing = []
    if console == "xbox360_ppc":
        raw = capture / f"fcap_{frame-1:05d}"
        if (raw/"frame.jsonl").is_file():
            sys.path.insert(0, str(ROOT / "targets/xbox360_ppc/port/tools"))
            import xb_gpu_pack
            xb_gpu_pack.build(raw, pack, game["game"], level["id"], frame)
    if not state.exists() and console not in ("gba_arm7", "xbox360_ppc"):
        missing.append("slot1.state")
    if not rec.exists():
        missing.append("session.ptrec")
    if console in ("saturn_sh2", "gamecube_ppc", "xbox360_ppc") and not (pack/"manifest.json").is_file():
        missing.append("gpupack/manifest.json")
    source = runner.paths["source"]
    if console == "xbox360_ppc" and "game_dir" in runner.paths:
        source = runner.paths["game_dir"] / "default.xex"
    meta = dict(schema="phangrade.stage1_checkpoint.v1", slug=game["game"], console=console,
                title=game.get("title", game["game"]), level_id=level["id"], level_index=level["index"],
                source_asset=level["source_asset"], source=str(source), capture_frame=frame,
                pre_state_frame=max(1, frame-2) if state.exists() else None,
                pre_state_file=state.name if state.exists() else None, ptrec_file=rec.name if rec.exists() else None,
                gpupack_dir=pack.name if any(pack.iterdir()) else None, missing=missing,
                native_exe=str(runner.paths["exe"]), input_script=scene.get("input", ""),
                native_args=json.loads((capture/"command.json").read_text(encoding="utf-8"))[1:],
                pads=scene.get("pads", game.get("pads", [])), ares_frame=scene.get("ares", {}).get("frame", frame),
                forcing=dict(mode=manifest["mode"], vfs_swaps=level["vfs_rules"], ram_writes=level["ram_rules"]),
                sync_anchors=level.get("sync_anchors", []))
    for config in (game, scene, manifest, level):
        for key, value in (config.get("reference") or {}).items():
            if key in ("xemu", "dolphin", "flycast", "mednafen", "xenia", "forcing"):
                meta.setdefault(key, {}).update(value)
    if console == "xbox_x86":
        meta.setdefault("xemu", {}).setdefault("vm", str(runner.out.parent / "xemu-vm"))
    if state.exists():
        with state.open("rb") as stream:
            header = stream.read(264)
        if len(header) == 264 and header[:8] == b"PGSTATE\0":
            meta["pre_state_frame"] = int.from_bytes(header[260:264], "little")
    route = checkpoint / "route_meta.json"
    route.write_text(json.dumps(meta, indent=2), encoding="utf-8")
    row["checkpoint"] = route.relative_to(runner.out.parent).as_posix()
    if missing:
        row["issues"].append("INCOMPLETE_CHECKPOINT")
        row["missing"] = missing
    return route


def triage(runner, route, actions, row):
    """Hand a flagged level to tools/qa/rdc_inspect.py (native pass deltas, .rdc and reference); its passes.json."""
    out = runner.out / "triage"
    result = rdc_inspect.triage(route, out, actions, timeout=runner.timeout)
    native = result["native"]
    capture = native.get("capture")
    row["triage"] = dict(mode=native.get("mode"), passes=native.get("passes"), rdc=[capture["rdc"]] if capture else [],
                         errors=result["errors"], summary=str(out / "rdc_summary.json"))
    return Path(native["passes"]) if native.get("passes") else None


def diagnose(args, drivers, level, runner, row, picture, route, selected):
    out = runner.out / "ref"
    reference = row.get("emulator", {}).get("reference")
    if selected:
        try:
            reference = ref_compare.reference_from_checkpoint(route, out, picture, drivers)
        except ref_backends.ERRORS as exc:
            row["issues"].append("REFERENCE_UNAVAILABLE")
            row["reference_error"] = str(exc)
            reference = None
    if reference:
        try:
            doc = ref_compare.compare_files(picture, reference, out, level["id"], checkpoint=route if selected else None)
            row["diff_sheet"] = (out/"diff_sheet.png").relative_to(args.out).as_posix()
            row["ref_compare"] = doc
            if selected and doc["status"] == "FAIL":
                row["issues"].extend(doc["defect_tags"])
            if selected and doc["status"] == "WARN":
                row["warnings"] = doc["defect_tags"]
        except ref_backends.ERRORS as exc:
            row["issues"].append("REFERENCE_ERROR")
            row["reference_error"] = str(exc)
    if args.triage_on_flag != "none" and (row["issues"] or row.get("warnings")):
        try:
            passes = triage(runner, route, args.triage_on_flag, row)
            if passes and row.get("ref_compare"):
                row["ref_compare"] = ref_compare.compare_files(picture, reference, out, level["id"], passes, checkpoint=route if selected else None)
        except (*ref_backends.ERRORS, *rdc_inspect.ERRORS) as exc:
            row["triage_error"] = str(exc)


def sweep(args, manifest, game, paths):
    with ref_backends.Backends(args.timeout) as drivers:
        if args.vlm_play:
            from tools.qa import sweep_play
            with sweep_play.server(args) as pool:
                return run_levels(args, manifest, game, paths, drivers, pool)
        return run_levels(args, manifest, game, paths, drivers)


def run_levels(args, manifest, game, paths, drivers, pool=None):
    scene = level_finder.scene_of(game, manifest["base_scene"], manifest["capture_frame"])
    chosen = sweep_options.select(manifest["levels"], args.coverage, args.only)
    rows, first = [], None
    for n, level in enumerate(chosen):
        folder = args.out / f'{level["id"]}-{uuid.uuid4().hex[:6]}'
        folder.mkdir(parents=True)
        row = dict(id=level["id"], index=level["index"], source_asset=level["source_asset"], issues=[], metrics={})
        try:
            runner = qa_sweep.Runner(game, scene, paths, folder, args.timeout, level_finder.rule_args(folder, level))
            checkpoint = None
            if args.save_checkpoints:
                checkpoint = folder / "checkpoint"
                (checkpoint / "gpupack").mkdir(parents=True)
            rules = runner.extra_args
            if (args.vlm_play or args.qasnap_compare) and not checkpoint:
                runner.extra_args = [*rules, "--record", "on", "--scene-dump-at", str(runner.frame),
                                     "--scene-state", "off", "--scene-dir", folder / "capture/scene"]
            runner.run("capture", checkpoint=checkpoint)
            runner.extra_args = rules
            route = bundle(runner, manifest, level, checkpoint, row) if checkpoint else None
            picture = qa_gates.frames(runner, "capture")[runner.frame - runner.first]
            row["picture"] = picture.relative_to(args.out).as_posix()
            issues, row["metrics"] = gates(runner, picture, args.wide)
            row["issues"].extend(issues)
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
            selected = args.ref_compare == "all" or (args.ref_compare == "sample" and n in (0, len(chosen)//2, len(chosen)-1))
            diagnose(args, drivers, level, runner, row, picture, route, selected)
            if args.vlm_play or args.qasnap_compare:
                from tools.qa import sweep_play
                sweep_play.checkpoints(args, runner, row, pool)
        except TimeoutError as e:
            row["issues"].append("TIMEOUT")
            row["error"] = str(e)
        except ref_backends.ERRORS as e:
            row["issues"].append("CRASH_OR_NO_CAPTURE")
            row["error"] = str(e)
        row["status"] = "FAIL" if row["issues"] else "WARN" if row.get("warnings") else "PASS"
        rows.append(row)
        print(row["id"], row["status"], " ".join(row["issues"] + row.get("warnings", [])), flush=True)
        write(args.out, manifest, rows)
    if sweep_options.custom(args) and rows:
        from tools.qa import sweep_report
        sweep_report.write(args, manifest, rows)
    else:
        level_collage.sweep_collage(args.out, rows, game.get("title", game["game"]))
    return rows


def write(out, manifest, rows):
    (out / "level_sweep.json").write_text(json.dumps(dict(game=manifest["game"], mode=manifest["mode"],
                                                          levels=rows), indent=1), encoding="utf-8")
    passed = sum(r["status"] == "PASS" for r in rows)
    lines = [f'# Level sweep: {manifest["game"]}', "",
             f'{passed} of {len(rows)} levels pass; forcing: {manifest["mode"]}, scene {manifest["base_scene"]}.', "",
             "| Level | File | Result | Issues | Picture |", "|---|---|---|---|---|"]
    for r in rows:
        issues = ", ".join(r["issues"] + r.get("warnings", [])) or (f'variant of {r["variant_of"]}' if "variant_of" in r else "")
        picture = f'[frame]({r["picture"]})' if "picture" in r else ""
        if r.get("checkpoint"):
            picture += f' [checkpoint]({r["checkpoint"]})'
        if r.get("diff_sheet"):
            picture += f' [diff]({r["diff_sheet"]})'
        for p in r.get("ref_compare", {}).get("culprit_passes", []):
            issues += f' pass {p["pass_index"]} draws {p["draw_range"]} IoU {p["iou_with_error_mask"]}'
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
    parser.add_argument("--save-checkpoints", action="store_true")
    parser.add_argument("--ref-compare", choices=("off", "sample", "all"), default="off")
    parser.add_argument("--triage-on-flag", choices=("none", "passes", "rdc", "passes,rdc"))
    sweep_options.add(parser)
    args = parser.parse_args(argv)
    sweep_options.validate(parser, args)
    if args.triage_on_flag is None:
        args.triage_on_flag = "none" if args.ref_compare == "off" else "passes,rdc"
    args.save_checkpoints |= args.ref_compare != "off" or args.triage_on_flag != "none"
    manifest = args.manifest or level_finder.WORK / f"{args.slug}_levels.json"
    manifest = json.loads(manifest.read_text(encoding="utf-8"))
    if manifest["status"] != "ready":
        parser.error(f'the manifest is not ready: {manifest["reason"]}')
    args.out = (args.out or level_finder.WORK / args.slug / "sweep").resolve()
    args.out.mkdir(parents=True, exist_ok=True)
    game = json.loads((ROOT / "tests/qa_scenes" / f"{args.slug}.json").read_text(encoding="utf-8"))
    try:
        rows = sweep(args, manifest, game, qa_sweep.resolve(game))
    except sweep_options.Stop as error:
        parser.error(error.args[1])
    if not rows:
        parser.error("no matching levels")
    print(args.out / "LEVEL_SWEEP.md")
    if sweep_options.custom(args):
        print(args.out / "COMPLETE_COVERAGE_REPORT.md")
    if sweep_options.incomplete(args, manifest, rows):
        print("Incomplete coverage: census contains more levels than the forcing manifest", file=sys.stderr)
        return 1
    return int(any(r["status"] == "FAIL" for r in rows))


if __name__ == "__main__":
    sys.exit(main())
