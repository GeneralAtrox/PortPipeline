"""Validate, synthesize and replay grammar-constrained save cases.

Nearest existing: tools/regress_project.py - runs translator checks without mutating or mounting save files.
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import save_sweep_auto as auto
from save_sweep_report import load_results, publish, republish
from save_sweep_schema import ROOT, digest, relative_path, require
from save_sweep_telemetry import case_criteria, classify, execute, gather, write_json

sys.path.insert(0, str(ROOT))
from core.filelock import LockTimeout, locked


def args_for(argv):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0],
        epilog="plan verifies packed saves offline. With --out it writes plan/ and, for automatic discovery, "
               "discovery/schema.json. Cold start: plan --auto-discover --game-dir GAME --exe PORT --iso MEDIA "
               "--out NEW. Reuse the bound schema for run or gate-checked synthesize.")
    parser.add_argument("command", choices=("validate", "plan", "synthesize", "run", "report", "all"))
    auto.options(parser)
    parser.add_argument("--schema", type=Path, help="v1/v2 JSON, optional field and replay rules in auto mode")
    parser.add_argument("--game-dir", type=Path)
    parser.add_argument("--base-save", action="append", default=[], metavar="NAME=PATH",
                        help="override a named donor and skip cold capture (repeatable)")
    parser.add_argument("--exe", type=Path)
    parser.add_argument("--iso", type=Path)
    parser.add_argument("--out", type=Path)
    parser.add_argument("--workers", type=int, default=min(4, max(1, (os.cpu_count() or 4) // 2)))
    selection = parser.add_mutually_exclusive_group()
    selection.add_argument("--only-baseline", action="store_true")
    selection.add_argument("--only", metavar="ID[,ID...]", help="Replay or synthesize only these mutations")
    parser.add_argument("--serial-perf-top", type=int, default=3, metavar="K",
                        help="After a parallel sweep, time the K slowest passing cases and a donor serially (0 disables)")
    parser.add_argument("--asan", action="store_true")
    parser.add_argument("--asan-exe", type=Path)
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--generate-diverse", action="store_true", help="Cover scenes and legal secondary pairs")
    parser.add_argument("--max-cases", type=int, help="Limit generated mutations in marginal coverage order")
    parser.add_argument("--seed", type=int, help="Tie-breaking seed for diverse generation")
    return parser.parse_args(argv)


def metadata(schema, args, fingerprints, exe):
    result = subprocess.run(["git", "rev-parse", "HEAD"], cwd=ROOT, capture_output=True, text=True, check=True)
    with exe.open("rb") as stream:
        exe_hash = hashlib.file_digest(stream, "sha256").hexdigest()
    disc = None
    if args.iso:
        path = args.iso.resolve()
        stat = path.stat()
        disc = {"path": str(path), "size": stat.st_size, "mtime_ns": stat.st_mtime_ns}
    return {**fingerprints, "git_commit": result.stdout.strip(), "exe_sha256": exe_hash, "iso": disc,
            "game_name": schema["game_name"], "game_id": schema["game_id"], "asan": args.asan,
            "perf_mode": "parallel_contended" if args.workers > 1 else "serial",
            "planned_mutations": len(schema.get("mutations", [])),
            "planned_baselines": len(fingerprints["donor_sha256"])}


def baseline_cases(grammar, bases):
    cases = []
    for name, (data, _) in bases.items():
        case = {"id": "baseline_" + name, "base": name, "baseline": True, "category": "Unmutated donor"}
        case["field"] = scene_label(grammar, data)
        cases.append(case)
    return cases


def mutation_cases(grammar, bases):
    for row in grammar.schema.get("mutations", []):
        data = grammar.changed(bases[row["base"]][0], row)
        case = dict(row, baseline=False)
        case["field"] = scene_label(grammar, data)
        if case["field"] is None and "dimensions" in row:
            case["field"] = next(iter(row["dimensions"].values()))
        raw = grammar.encode(data)
        yield case, grammar.layers[row["base"]].outer(raw) if grammar.layers else raw


def selected_cases(grammar, bases, only):
    selected = {item.strip() for item in only.split(",")} if only is not None else set()
    cases = list(mutation_cases(grammar, bases))
    unknown = selected - {case["id"] for case, _ in cases}
    require(not unknown, "unknown mutation IDs: " + ", ".join(sorted(unknown)))
    return [(case, raw) for case, raw in cases if not selected or case["id"] in selected]


def scene_label(grammar, data):
    if fields := grammar.format.get("scene_fields"):
        return [grammar.field(data, name) for name in fields]
    if {"field_id", "field_variant"} <= grammar.fields.keys():
        return f"{grammar.field(data, 'field_id'):03d}{grammar.field(data, 'field_variant')}"
    return None


def command_args(schema, case, exe, iso, run_dir):
    frames = case.get("frames", schema["frames"])
    timeout = schema["timeout_seconds"]
    perf = case.get("perf_from_frame", schema.get("perf_from_frame", 0))
    criteria = case_criteria(schema, case)
    shots = set(schema.get("shot_frames", []) + case.get("shot_frames", []) + [frames])
    if criteria.get("require_frame_change_from_menu"):
        shots.add(criteria.get("menu_frame", 2500))
    shot_frames = ",".join(str(f) for f in sorted(shots) if 0 < f <= frames)
    script = ",".join(x for x in [schema.get("load_input_script", ""), case.get("append_input", "")] if x)
    save, mount_root, companions = mount_paths(schema["save_format"], run_dir)
    cards = [str(save), *map(str, companions)]
    require(not companions or all("," not in p for p in cards), "comma in a multi-card mount path")
    context = {"exe": str(exe), "iso": str(iso or ""), "save_path": ",".join(cards),
               "save_dir": str(mount_root), "frames": frames, "shot_frames": shot_frames,
               "perf_from_frame": perf, "timeout_seconds": timeout, "input_script": script,
               "log_path": str(run_dir / "run.log"), "mount_flag": schema["save_format"].get("mount_flag", "")}
    template = schema["exe_cmd"]
    if schema.get("bootstrap", {}).get("default_replay") and iso and "{iso}" not in template:
        template = auto.boot.command(schema["console"], iso)
    cmd = [s.format_map(context) for s in template]
    require(cmd and cmd[0] == str(exe), "exe_cmd must start with {exe}")
    if "--perf-from" in cmd and "--play-frames" not in cmd:
        start = cmd[cmd.index("--perf-from") + 1]
        if start.startswith("load+") or int(start) > 0:
            cmd += ["--play-frames", str(run_dir / "play.frames.csv")]
    require("--headless" in cmd and "--live-input" not in cmd, "exe_cmd must select headless scripted operation")
    require(type(timeout) in (float, int) and 0 < timeout <= 3600, "invalid replay timeout")
    return cmd, timeout, script


def mount_paths(fmt, folder):
    mode = fmt.get("mount_mode", "cli_card_arg" if fmt["container"] == "gci" else "save_dir")
    require(mode in {"cli_card_arg", "save_dir", "relative_path", "log_dir"}, f"unknown mount mode {mode}")
    default = "mutated.gci" if mode == "cli_card_arg" else "save/profile.json"
    save = folder / relative_path(fmt.get("relative_path", default))
    root = folder / relative_path(fmt["mount_root"]) if "mount_root" in fmt else save.parent
    count = len(fmt.get("companion_saves", [])) + len(fmt.get("bootstrap_cards", []))
    companions = [folder / f"companion_{i:02d}.gci" for i in range(1, count + 1)]
    require(not companions or mode == "cli_card_arg", "companion saves require a card mount")
    return save, root, companions


def copy_seed(source, destination, link):
    directory = source.is_dir()
    require(directory or source.is_file(), f"missing seed source {source}")
    destination.parent.mkdir(parents=True, exist_ok=True)
    if link:
        try:
            if not directory:
                os.link(source, destination)
            elif os.name == "nt":
                from _winapi import CreateJunction
                CreateJunction(str(source.resolve()), str(destination))
            else:
                destination.symlink_to(source.resolve(), target_is_directory=True)
            return
        except OSError:
            pass
    if directory:
        shutil.copytree(source, destination, copy_function=shutil.copyfile)
    else:
        shutil.copyfile(source, destination)


def prepare_save(grammar, folder, data, base=None):
    fmt = grammar.format
    save, root, companions = mount_paths(fmt, folder)
    cards = list(fmt.get("companion_saves", []))
    cards.extend(grammar.directory / relative_path(src) for src in fmt.get("bootstrap_cards", []))
    seeds = [(dst, src, False) for dst, src in zip(companions, cards)]
    for key, link in (("seed_files", False), ("seed_readonly_links", True)):
        seeds.extend((folder / relative_path(dst), src, link) for dst, src in fmt.get(key, {}).items())
    if grammar.layers:
        seeds.extend((folder / relative_path(dst), grammar.directory / relative_path(src), False)
                     for dst, src in fmt.get("bootstrap_files", {}).items())
    paths = [save, *(folder / name for name in ("run.log", "process.log", "play.frames.csv", "shots"))]
    if grammar.layers:
        paths.extend(save.parent / relative_path(x["relative_path"])
                     for x in grammar.schema["container"].get("companions", []))
    for dst, _, link in seeds:
        require(all(dst != p and dst not in p.parents and p not in dst.parents for p in paths),
                f"overlapping save or seed destination {dst}")
        require(not link or (root != dst and dst not in root.parents),
                f"read-only seed destination covers the mount root {dst}")
        paths.append(dst)
    for dst, src, link in seeds:
        copy_seed(src if isinstance(src, Path) else grammar.game_dir / relative_path(src), dst, link)
    root.mkdir(parents=True, exist_ok=True)
    save.parent.mkdir(parents=True, exist_ok=True)
    if grammar.layers:
        import save_layers
        save_layers.write(grammar, base, save, data)
    else:
        save.write_bytes(data)


def run_case(grammar, case, data, args, exe, *, donor=None, perf_mode="serial", group="runs"):
    parent = args.out / group / case["id"]
    parent.mkdir(parents=True, exist_ok=True)
    # A clean attempt directory prevents stale screenshots or sidecars from passing a rerun.
    directory = parent if not any(parent.iterdir()) else Path(tempfile.mkdtemp(prefix="retry-", dir=parent))
    cmd, timeout, script = command_args(grammar.schema, case, exe, args.iso, directory)
    prepare_save(grammar, directory, data, case["base"])
    if grammar.layers and grammar.layers[case["base"]].kind == "con":
        import save_layers
        save, root, _ = mount_paths(grammar.format, directory)
        save_layers.stage_package(save, root)
    (directory / "shots").mkdir(exist_ok=True)
    (directory / "command.txt").write_text(subprocess.list2cmdline(cmd) + "\n", encoding="utf-8")
    process = execute(cmd, directory, timeout, args.asan, perf_mode)
    row = gather(directory, args.out, case, process, grammar.schema, args.asan, donor=donor, perf_mode=perf_mode)
    row["save_sha256"] = digest(data)
    row["input_script"] = script
    write_json(directory / "result.json", row)
    print(f"{group}/{case['id']}: {row['verdict']} ({row['wall_seconds']:.1f}s)", flush=True)
    return row


def checked_proof(out, frame):
    path, expected = frame.get("path"), frame.get("frame_sha256")
    return bool(path and expected and (out / path).is_file() and digest((out / path).read_bytes()) == expected)


def reusable(out, meta, schema):
    seeds = ("seed_files", "seed_readonly_links", "companion_saves", "bootstrap_files", "bootstrap_cards")
    if schema.get("container", {}).get("companions") or any(schema["save_format"].get(key) for key in seeds):
        return []
    if not (out / "coverage.json").is_file():
        return []
    previous = load_results(out)
    identity = ("schema_semantic_sha256", "donor_sha256", "exe_sha256", "iso", "asan")
    if not all(previous.get(k) == meta[k] for k in identity):
        return []
    rows = previous["baselines"]
    criteria = case_criteria(schema, {"baseline": True})
    if len(rows) == meta["planned_baselines"] and all(
            row["verdict"] == "PASS" and row.get("perf_mode") in {"serial", "donor_check"} and
            checked_proof(out, row["final_frame"]) and
            (not criteria.get("require_frame_change_from_menu") or checked_proof(out, row["menu_frame"])) and
            classify(row, criteria, schema["frames"], schema.get("console"))[0] == "PASS" for row in rows):
        return rows
    return []


def serial_timing(grammar, baselines, bases, donors, mutations, results, args, exe):
    slow = sorted((r for r in results if r["verdict"] == "PASS" and r["make_ms_p99"] is not None),
                  key=lambda r: (-r["make_ms_p99"], r["id"]))[:args.serial_perf_top]
    if not slow or args.workers == 1:
        return []
    cases = {case["id"]: (case, raw) for case, raw in mutations}
    control = next(case for case in baselines if case["base"] == slow[0]["base"])
    row = run_case(grammar, control, grammar.baseline(*bases[control["base"]]), args, exe, group="serial-perf")
    checks = {**donors, row["base"]: row}
    return [row] + [run_case(grammar, *cases[r["id"]], args, exe, group="serial-perf",
                             donor=checks[r["base"]])
                    for r in slow]


def run(grammar, bases, fingerprints, args):
    schema = grammar.schema
    exe = args.asan_exe if args.asan else args.exe
    require(exe and exe.is_file(), "supply an existing --exe or --asan-exe")
    exe = exe.resolve()
    require(args.workers > 0, "--workers must be positive")
    require(args.serial_perf_top >= 0, "--serial-perf-top cannot be negative")
    meta = metadata(schema, args, fingerprints, exe)
    cases = baseline_cases(grammar, bases)
    mutations = [] if args.only_baseline else selected_cases(grammar, bases, args.only)
    if args.only or args.only_baseline:
        meta["planned_mutations"] = len(mutations)
    if args.dry_run:
        for case in cases + [case for case, _ in mutations]:
            folder = args.out / "runs" / case["id"]
            cmd, _, _ = command_args(schema, case, exe, args.iso, folder)
            print(subprocess.list2cmdline(cmd))
        return 0
    args.out.mkdir(parents=True, exist_ok=True)
    baselines = [] if args.only_baseline else reusable(args.out, meta, schema)
    if not baselines:
        for case in cases:
            raw = grammar.baseline(*bases[case["base"]])
            mode = "serial" if args.workers == 1 else "donor_check"
            row = run_case(grammar, case, raw, args, exe, perf_mode=mode)
            baselines.append(row)
            if row["verdict"] != "PASS":
                publish(args.out, meta, baselines, [], "BASE_SAVE_FAILED")
                return 2
    if args.only_baseline:
        publish(args.out, meta, baselines, [], "BASELINE_PASSED")
        return 0
    donors = {row["base"]: row for row in baselines}
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.workers) as pool:
        futures = [pool.submit(run_case, grammar, case, raw, args, exe, donor=donors[case["base"]],
                               perf_mode=meta["perf_mode"]) for case, raw in mutations]
        results = [future.result() for future in futures]
    meta["serial_timings"] = serial_timing(grammar, cases, bases, donors, mutations, results, args, exe)
    status = "PASS" if all(row["verdict"] == "PASS" for row in results + meta["serial_timings"]) else "SWEEP_FAILED"
    publish(args.out, meta, baselines, results, status)
    return 0 if status == "PASS" else 1


def synthesize(grammar, bases, fingerprints, args):
    gate = load_results(args.out)
    identity = ("schema_semantic_sha256", "donor_sha256")
    require(all(gate.get(k) == fingerprints[k] for k in identity) and
            len(gate["baselines"]) == len(bases) and all(r["verdict"] == "PASS" for r in gate["baselines"]),
            "matching successful live donor gate is required before synthesis")
    for case, raw in selected_cases(grammar, bases, args.only):
        if args.dry_run:
            print(case["id"], digest(raw))
            continue
        folder = args.out / "saves" / case["id"]
        folder.mkdir(parents=True, exist_ok=True)
        has_seeds = any(grammar.format.get(key) for key in ("seed_files", "seed_readonly_links", "companion_saves"))
        directory = Path(tempfile.mkdtemp(prefix="retry-", dir=folder)) if (has_seeds or grammar.layers) and any(folder.iterdir()) else folder
        prepare_save(grammar, directory, raw, case["base"])
    return 0


def main(argv=None):
    args = args_for(argv)
    try:
        if args.auto_discover:
            require(args.command != "report", "report cannot discover saves")
        else:
            require(not (args.fresh_save or args.trace or args.bootstrap_input or args.member or args.xbox_layout or
                         args.profile), "discovery options require --auto-discover")
        if args.command not in ("validate", "plan"):
            require(args.out, "--out is required")
        if args.out:
            args.out = args.out.resolve()
        if args.command == "report":
            with locked(args.out / "coverage.json", wait=0):
                republish(args.out)
            return 0
        require(args.schema or args.auto_discover, "supply --schema or --auto-discover")
        if args.iso:
            args.iso = args.iso.resolve()
        if args.command == "validate" and not (args.auto_discover or args.base_save or args.generate_diverse):
            schema = json.loads(args.schema.read_bytes())
            if schema.get("draft") is True and not schema.get("base_saves"):
                from save_sweep_schema import validate_draft
                validate_draft(schema, args.schema.parent)
                print("Draft schema valid. Gate 0A requires a fresh save.")
                return 0
        with tempfile.TemporaryDirectory() as work:
            return sweep(args, *auto.load(args, Path(work)))
    except (OSError, ValueError, LookupError, TypeError, AttributeError, OverflowError, struct.error, subprocess.SubprocessError, LockTimeout) as exc:
        print(f"save sweep: {exc}", file=sys.stderr)
        return 2


def sweep(args, grammar, bases, fingerprints):
    if "diverse_plan" in fingerprints:
        from save_sweep_diverse import coverage
        plan = fingerprints["diverse_plan"]
        cases = grammar.schema["mutations"]
        if args.only:
            ids = {i.strip() for i in args.only.split(",")}
            cases = [case for case in cases if case["id"] in ids]
            require(len(cases) == len(ids), "unknown generated mutation ID")
        if args.only_baseline:
            cases = []
        scenes = [c for c in cases if "dimensions" in c]
        plan["covered"] = coverage(scenes + plan.get("baseline_scenes", []), plan["dimensions"])
        print(json.dumps(plan), flush=True)
        if args.dry_run and args.command != "plan":
            for case in cases:
                print(json.dumps(case))
    print(f"Gate 0A passed: {len(bases)} donors, {len(grammar.schema.get('mutations', []))} validated mutations",
          flush=True)
    if args.command == "plan" or (args.command == "validate" and grammar.layers):
        cases = [(c, grammar.baseline(*bases[c["base"]])) for c in baseline_cases(grammar, bases)]
        if not args.only_baseline:
            cases.extend(selected_cases(grammar, bases, args.only))
        auto.offline_plan(args, grammar, cases, prepare_save, mount_paths)
    if args.command in ("validate", "plan"):
        return 0
    if args.dry_run and args.command != "synthesize":
        return run(grammar, bases, fingerprints, args)
    with locked(args.out / "coverage.json", wait=0):
        if args.command == "synthesize":
            return synthesize(grammar, bases, fingerprints, args)
        return run(grammar, bases, fingerprints, args)


if __name__ == "__main__":
    sys.exit(main())
