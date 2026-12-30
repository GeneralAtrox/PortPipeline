"""Bind static save discovery, runtime samples and checksum evidence to a v2 sweep.

Nearest existing: tools/save_discover.py - emits an unbound static draft without runtime evidence.
"""
import json
import shutil
import struct
import tempfile
from pathlib import Path

import save_bootstrap as boot
import save_layers
from save_checksum_solver import solve
from save_discover import discover, schema_for
from save_sweep_schema import Grammar, ID, digest, numeric_layout, offset, require
from save_sweep_telemetry import write_json


def options(parser):
    group = parser.add_argument_group("automatic save discovery")
    group.add_argument("--auto-discover", action="store_true",
                       help="bind --game-dir to fresh captures, an optional schema and donor overrides")
    group.add_argument("--fresh-save", type=Path, action="append", default=[], metavar="PATH",
                       help="use a captured S0 instead of booting; repeat for S1 checksum evidence")
    group.add_argument("--trace", type=Path, metavar="JSONL", help="runtime --trace-save-io evidence")
    group.add_argument("--bootstrap-input", metavar="SCRIPT", help="headless --input route for both fresh runs")
    group.add_argument("--member", help="select VMU, SBUP, card or package filename, or MPK slot")
    group.add_argument("--xbox-layout", choices=("header", "framed", "trailer", "raw"),
                       help="import a copy into the port's virtual Xbox layout")
    group.add_argument("--profile", action="append", choices=("unlock_all", "max_progression_safe", "per_scene"),
                       help="select positive synthesis profiles (repeatable, default uses bound fields)")


def inputs(args, schema, root):
    declared = schema.get("base_saves", {})
    donors = {name: (args.game_dir / path).resolve() for name, path in declared.items()}
    for item in args.base_save:
        name, sep, path = item.partition("=")
        require(sep and path and ID.fullmatch(name), "--base-save expects NAME=PATH")
        donors[name] = Path(path).resolve()
    require(not (args.fresh_save and args.base_save), "choose --fresh-save or --base-save")
    require(not args.bootstrap_input or not (args.fresh_save or donors), "--bootstrap-input requires a cold start")
    traces = [args.trace.read_bytes()] if args.trace else []
    if args.fresh_save:
        samples = [p.resolve() for p in args.fresh_save]
        keys = [next(iter(declared)) if len(declared) == 1 else "fresh_s0"]
        method = "fresh"
    elif donors:
        keys, samples = list(donors), list(donors.values())
        method = "donor"
    else:
        samples, logs = boot.capture(args, schema, root)
        traces.extend(logs)
        keys, method = ["fresh_s0"], "headless"
    schema.setdefault("bootstrap", {})["method"] = method
    if traces:
        data = b"".join(b if b.endswith(b"\n") else b + b"\n" for b in traces)
        (root / "save_trace.jsonl").write_bytes(data)
        schema["bootstrap"]["trace_sha256"] = digest(data)
    return keys, samples, list(boot.events(traces, schema["console"]))


def bind_fields(fmt, evidence, trace, layers):
    """Resolve annotated RAM fields only where a write covers the entire scalar."""
    layer = layers[0]
    spec = layer.spec
    name = spec.get("vms_filename") or spec.get("filename") or spec.get("member")
    if layer.kind == "sbup":
        name = layer.files[layer.slot][0][:12].rstrip(b"\0").decode("latin1")
    if layer.kind in ("vmu", "vms") and layer.files:
        name = layer.files[layer.slot].name.decode("latin1")
    if layer.kind == "gci":
        name = layer.raw[8:40].split(b"\0")[0].decode("latin1")
    if layer.kind == "udata":
        name = spec.get("source_filename", layer.source.name)
    writes = []
    for row in trace:
        if row.get("op", "write") != "write":
            continue
        path = row.get("path", "").replace("\\", "/")
        if name and path and not ("/" + path).casefold().endswith(("/" + name).casefold()):
            continue
        if layer.kind == "gci" and "gci_offset" not in row.get("extra", {}):
            continue
        # A controller pak event is bank-relative, not relative to the selected note.
        if layer.kind != "mpk":
            writes.append(row)
    for field, rule in fmt["fields"].items():
        if "offset" in rule or "ram_addr" not in rule:
            continue
        addr, width = offset(rule["ram_addr"]), struct.calcsize(numeric_layout(rule["type"])[0])
        offsets = set()
        for row in writes:
            buf = row.get("guest_buf", 0)
            if buf and buf <= addr and addr + width <= buf + row["size"]:
                offsets.add(offset(row.get("extra", {}).get("gci_offset", row["offset"])) + addr - buf)
        require(len(offsets) == 1, f"{field}: missing or ambiguous trace binding")
        rule["offset"] = offsets.pop()
    # Only direct file-relative accesses can inherit observed progression values.
    for rows in evidence["accesses"].values():
        for row in rows:
            if row["base"].lower() not in {"file_bytes", "file_data", "save_file"}:
                continue
            off, bits = row["offset"], row["bits"]
            rule = fmt["fields"].get(f"field_{off:x}_{bits}")
            if not rule or "progression" not in row["hints"] or "role" in rule:
                continue
            endian = "big" if rule["type"].endswith("_be") else "little"
            values = sorted({int.from_bytes(x.raw[off:off + bits // 8], endian) for x in layers})
            if len(values) > 1:
                rule.update(role="unlock" if "unlock" in row["hints"] else "progression", values=values)
    return writes


def bind_checks(schema, evidence, samples, trace, root):
    grammar = Grammar(schema, root)
    layers = [save_layers.Layer(grammar, sample) for sample in samples]
    first = layers[0]
    fmt = schema["save_format"]
    fmt.setdefault("byte_size", len(first.raw))
    writes = bind_fields(fmt, evidence, trace, layers)
    raw = [layer.raw for layer in layers]
    kind = {"vmu": "vms", "vms": "vms", "gci": "gci", "udata": "xbox"}.get(first.kind, "raw")
    if schema.get("checksums"):
        result = dict(samples=len(set(raw)), checksums=schema["checksums"], declared=True, mode_c_needed=False)
    else:
        result = solve(raw, kind, writes, evidence, first.spec.get("layout", "auto"))
        schema["checksums"] = result["checksums"]
    write_json(root / "checksum_solution.json", result)
    if result.get("provisional"):
        print("Provisional checksum evidence (one distinct sample).")
    if result["mode_c_needed"]:
        print("Payload checksum unresolved. Only the baseline can be checked without declared checksums.")
    grammar = Grammar(schema, root)
    for data in raw:
        grammar.validate_base(data)
    return grammar, layers, result


def profiles(args, grammar, keys, layers):
    import save_synthesize
    schema = grammar.schema
    selected = args.profile or []
    plan = schema.get("diverse_plan")
    scenes = args.generate_diverse or "per_scene" in selected or (
        not selected and (plan.get("enabled", True) if plan is not None else bool(grammar.format.get("scene_fields"))))
    if scenes:
        schema.setdefault("diverse_plan", {})["enabled"] = True
    elif plan is not None:
        plan["enabled"] = False
    if schema.get("mutations") and not selected:
        return
    requested = selected or [p for p in ("unlock_all", "max_progression_safe")
                             if save_synthesize.profile_changes(grammar, p)]
    positive = [p for p in requested if p != "per_scene"]
    mutations = []
    for key, layer in zip(keys, layers):
        data = grammar.parse(layer.raw)
        for row, raw in save_synthesize.cases(grammar, key, data, layer.raw, positive):
            if raw == grammar.baseline(data, layer.raw):
                continue
            name = row["id"] if len(keys) == 1 else row["id"] + "_" + key
            mutations.append(dict(row, id=name, category=row["id"]))
    schema["mutations"] = mutations


def bind(args, root):
    require(args.game_dir and args.game_dir.is_dir(), "--auto-discover needs --game-dir INTEGRATION")
    args.game_dir = args.game_dir.resolve()
    evidence = discover(args.game_dir)
    write_json(root / "save_discovery.json", evidence)
    schema = schema_for(evidence)
    fmt = schema["save_format"]
    del fmt["relative_path"]
    schema["exe_cmd"] = boot.command(schema["console"], args.iso)
    supplied = {}
    if args.schema:
        supplied = json.loads(args.schema.read_bytes())
        require(supplied.get("schema_version") in (1, 2), "unsupported schema version")
        require(supplied.get("console", schema["console"]) == schema["console"], "schema console mismatch")
        if supplied.get("draft"):
            supplied.pop("exe_cmd", None)
            supplied["save_format"].pop("relative_path", None)
        fmt = {**fmt, **supplied.get("save_format", {})}
        schema.update(supplied, save_format=fmt)
        if "checksum" in supplied and "checksums" not in supplied:
            schema["checksums"] = [supplied["checksum"]]
        for row in schema["checksums"]:
            if "digest_plugin" in row:
                row["digest_plugin"] = str((args.schema.parent / row["digest_plugin"]).resolve())
    if "exe_cmd" not in supplied:
        schema.setdefault("bootstrap", {})["default_replay"] = True
    schema.pop("draft", None)
    schema.update(schema_version=2, game_dir=str(args.game_dir))
    keys, samples, trace = inputs(args, schema, root)
    boot.adapt(args, schema, samples, root, evidence["filenames"])
    schema["base_saves"] = dict(zip(keys, map(str, samples)))
    grammar, layers, result = bind_checks(schema, evidence, samples, trace, root)
    profiles(args, grammar, keys, layers)
    active = schema["mutations"] or schema.get("diverse_plan", {}).get("enabled")
    require(not active or not result["mode_c_needed"], "unresolved payload: declare checksums before mutation")
    if not active:
        print("Baseline only. No supported field domain or explicit mutation was bound.")
    schema["bootstrap"]["auto_discovered"] = True
    write_json(root / "schema.json", schema)
    args.schema = root / "schema.json"
    args.base_save = []


def load(args, scratch):
    from save_sweep_schema import read_inputs
    if args.command == "synthesize" and args.auto_discover:
        require(not (args.schema or args.fresh_save or args.trace or args.bootstrap_input or args.member or
                     args.xbox_layout or args.profile), "use the exact discovery inputs from the successful run")
        args.schema = args.out / "discovery/schema.json"
        require(args.schema.is_file(), "synthesize needs an existing run --auto-discover in --out")
        args.auto_discover = False
    persistent = args.auto_discover and args.out and not args.dry_run
    root = args.out / "discovery" if persistent else scratch / "discovery"
    if args.auto_discover:
        require(not root.exists(), f"{root} exists; reuse --schema {root / 'schema.json'} or select a new --out")
        root.mkdir(parents=True)
    try:
        if args.auto_discover:
            bind(args, root)
        return read_inputs(args.schema.resolve(), args.game_dir, args.iso, args.base_save,
                           diverse=args.generate_diverse, seed=args.seed, max_cases=args.max_cases)
    except Exception:
        if persistent:
            shutil.rmtree(root)
        raise


def offline_plan(args, grammar, cases, prepare_save, mount_paths):
    """Prove the actual mount round trip. This produces no live baseline verdict."""
    dest = args.out / "plan" if args.command == "plan" and args.out and not args.dry_run else None
    if dest:
        require(not dest.exists(), f"{dest} already exists")
        dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=dest.parent if dest else None) as work:
        root = Path(work) / "plan"
        rows = []
        for case, raw in cases:
            name = case["base"]
            folder = root / case["id"]
            folder.mkdir(parents=True)
            path, _, _ = mount_paths(grammar.format, folder)
            prepare_save(grammar, folder, raw, name)
            if grammar.layers:
                layer = grammar.layers[name]
                if layer.kind == "xcontent":
                    from save_containers import unpack_record
                    path /= unpack_record(layer.record)["name"]
                reopened = save_layers.Layer(grammar, path).raw
                expected = layer.outer(raw)
                # A loose VMS may gain block padding when mounted on a card.
                if layer.kind == "vmu" and not layer.files:
                    require(not any(reopened[len(expected):]), "unexpected VMU padding")
                    reopened = reopened[:len(expected)]
                require(reopened == expected, "packed save differs from sealed payload")
            else:
                reopened = path.read_bytes()
                require(reopened == raw, "packed save differs from planned bytes")
            grammar.validate_base(reopened)
            row = {**case, "path": path.relative_to(root).as_posix(), "file_sha256": digest(reopened)}
            rows.append(row)
            if args.command == "plan":
                print(json.dumps(row))
        if dest:
            write_json(root / "manifest.json", dict(cases=rows))
            root.rename(dest)
