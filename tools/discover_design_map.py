"""Discover player fields in native console ports from matched headless interventions.

Nearest existing: extract_design.py - needs a map before it can emit any hooks.
Pass media switches after --. For a state use --start with its guest vblank.
--rebuild accepts a JSON argv array. It must build the same executable with
PORT_LUA_MAP and PORT_LUA_IMAGE.
No rebuild means Tier 2 requires an executable already carrying these descriptors.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
import design_formats
import extract_design
from design_discover import axes, harness, static_miner, ram_scanner, synth_lua, validator

CONSOLES = dict(dreamcast="dc_bin", saturn="saturn_sh2", gamecube="dol", xbox="xbe",
                xbox360="xex_pe", n64="n64_rom")


def write(path, obj):
    path.write_text(json.dumps(obj, indent=2, allow_nan=False)+"\n", encoding="utf-8")


def binary(ws, explicit):
    if explicit:
        return explicit.resolve()
    for directory in (ws, ws/"decomp", ws/"ws"):
        project = directory/"project.json"
        if project.exists():
            name = json.loads(project.read_text(encoding="utf-8")).get("binary")
            if name and (directory/name).exists():
                return directory/name
    if (ws/"cart.z64").is_file():
        return ws/"cart.z64"
    raise ValueError("supply the local executable image with --binary")


def discover(a, args):
    out = a.out.resolve()
    out.mkdir(exist_ok=True, parents=True)
    fmt = CONSOLES[a.console]
    image = binary(a.ws.resolve(), a.binary)
    spec = dict(format=fmt, endian=design_formats.FORMATS[fmt][0], game_id=a.game)
    if a.base is not None:
        spec["base"] = hex(a.base)
    if fmt in ("xbe", "xex_pe") and image.suffix.lower() == ".bin":
        spec["layout"] = "mapped"
        meta = image.with_suffix(".json")
        if meta.exists() and a.base is None:
            info = json.loads(meta.read_text())
            spec["base"] = info.get("load_address", info.get("base", design_formats.FORMATS[fmt][1]))
    data, spans = extract_design.sections(spec, image)
    spec["sha256"] = hashlib.sha256(data).hexdigest()
    static = static_miner.mine(a.ws, a.console, data, spans, spec["endian"], a.sources)
    write(out/"static.json", static)
    synth_lua.emit(out, spec, [])
    report = dict(game=a.game, console=a.console, stage_a=len(static["candidates"]),
                  stage_b=None, gates=[], verified=[])
    write(out/"verification.json", report)
    if a.static_only:
        return
    try:
        length = a.length or (60 if a.probe_profile == "standard" else 180)
        h = harness.Harness(a.exe, args, out/"runs", a.seed, a.start, length, a.timeout, a.console, a.probe_profile)
        runs = h.collect()
        write(out/"runs.json", runs)
        if len(runs) != len(h.branches) or not all(map(validator.good, runs.values())):
            raise ValueError("missing or unsuccessful branch")
        ram = ram_scanner.scan(runs, a.console, spec["endian"], static, a.limit)
        report["stage_b"] = len(ram["candidates"])
        write(out/"ram.json", ram)
        ram_scanner.writers(h, ram["candidates"])
        write(out/"writers.json", ram)
        chosen = [c for c in ram["candidates"] if c.get("writer", {}).get("guest_pc")]
        pending = out/"proposed"
        synth_lua.emit(pending, spec, list({c["writer"]["guest_pc"]: c for c in reversed(chosen)}.values()))
        survivors, held = [], set()
        # A shared writer (a vector copy) also stores followers: test in rank order until one field passes.
        # A missing symbol prevents a hook, but still permits a causal RAM probe.
        for c in chosen or ram["candidates"][:1]:
            if (c.get("writer", {}).get("guest_pc"), c["label"].split("_")[0]) in held:
                continue
            row = validator.evaluate(h, runs, c, spec, None)
            report["gates"].append(row)
            if (row["tier1"] or {}).get("passed") and c.get("writer"):
                survivors.append((c, row))
                held.add((c["writer"]["guest_pc"], c["label"].split("_")[0]))
            write(out/"verification.json", report)
        # One writer often stores X and Z side by side: bundle them under a single Movement Speed slider.
        for i, (c, row) in enumerate(survivors):
            if c["label"].startswith(("position_", "velocity_")):
                group = axes.pair_movement_axes(h, runs, c, spec)
                if "axes" in group:
                    row["tier1_siblings"] = [dict(address=x["address"], label=x["label"], tier1=x["tier1"]) for x in group["axes"][1:]]
                    row["key"] = synth_lua.key(group)
                    survivors[i] = (group, row)
        verified = []
        if survivors:
            validated = out/"interventions"
            mapping, _ = synth_lua.emit(validated, spec, [c for c, _ in survivors])
            extract_design.generate(mapping, image)
            if a.rebuild:
                argv = json.loads(a.rebuild)
                if not isinstance(argv, list) or not argv or not all(isinstance(x, str) for x in argv):
                    raise ValueError("--rebuild expects a JSON argv array")
                subprocess.run(argv, check=True, timeout=a.build_timeout,
                               env=dict(os.environ, PORT_LUA_MAP=str(validated/"design_map.json"),
                                        PORT_LUA_IMAGE=str(image)))
                for branch in {m["branch"] for c, _ in survivors for m in c.get("axes") or [c]}:
                    control = h.run(branch, label="retail")
                    if not validator.good(control) or validator.signature(control) != validator.signature(runs[branch]):
                        raise ValueError("rebuilt retail control diverged")
                    runs[branch] = control
        for c, row in survivors:
            # Load a single callback so a bad hypothesis cannot disable a different trial.
            _, single = synth_lua.generate(spec, [c])
            row["tier2"] = (validator.tier2_group(h, runs, c, spec["endian"], single) if "axes" in c else
                            validator.tier2(h, runs[c["branch"]], c, spec["endian"], single))
            row["verified"] = row["tier2"]["passed"]
            if row["verified"]:
                verified.append(c)
                report["verified"].append(row["key"])
            write(out/"verification.json", report)
        synth_lua.emit(out, spec, verified)
    except Exception as e:
        report["error"] = str(e)
        raise
    finally:
        write(out/"verification.json", report)


def main(argv):
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--console", choices=CONSOLES, required=True)
    p.add_argument("--game", required=True)
    for name in ("ws", "exe", "out", "binary", "seed"):
        p.add_argument("--"+name, type=Path, required=name in ("ws", "out"))
    p.add_argument("--sources", type=Path, action="append", default=[])
    p.add_argument("--base", type=lambda n: int(n, 0))
    p.add_argument("--start", type=int)
    p.add_argument("--length", type=int, help="vblanks per branch (default 60, or 180 with a combat profile)")
    p.add_argument("--probe-profile", choices=harness.PROFILES, default="standard",
                   help="standard: movement and one attack; combat: movement and five combat branches; full: both")
    p.add_argument("--limit", type=int, default=24, choices=range(1, 257))
    p.add_argument("--timeout", type=int, default=120)
    p.add_argument("--build-timeout", type=int, default=1800)
    p.add_argument("--static-only", action="store_true")
    p.add_argument("--rebuild")
    split = argv.index("--") if "--" in argv else len(argv)
    a = p.parse_args(argv[:split])
    if not a.static_only and not a.exe:
        p.error("--exe is required for replay")
    discover(a, argv[split+1:])


if __name__ == "__main__":
    main(sys.argv[1:])
