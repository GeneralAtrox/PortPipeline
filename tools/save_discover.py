"""Generate a donor-free save_discovery.json and draft save_sweep schema.json.

Run with --game INTEGRATION [--out DIRECTORY]. All evidence is static. A future
sweep supplies --base-save fresh=PATH for the game's own newly created save.

Nearest existing: tools/save_sweep.py - applies a known grammar and requires a base save.
"""
import argparse
import json
import re
from collections import defaultdict
from pathlib import Path

from save_discover_fields import access_map, address, buffers, checks, contracts, ordered_helpers
from save_discover_graph import Graph, CONSOLES
from save_sweep_schema import validate_draft

FILENAME = re.compile(r"(?i)^(?:[\w%.-]+:[\\/])?[\w% .\\/-]{1,100}\.(?:sav[e]?|dat|bin|rec|tri|sys|vms|gci|"
                      r"eep|sra|fla|bup|mpk|txt|[0-9]{2,3}|%0?\d*d)$")
SLOT = re.compile(r"%0?\d*[diu]|\.\d{2,3}$")


def paths(graph):
    """Breadth-first reverse edges. Include sibling helpers at the next depth only."""
    reverse = defaultdict(set)
    for key, values in graph.calls.items():
        for target in values:
            reverse[target].add(key)
    depth = {k: 0 for k in graph.anchors}
    direction = defaultdict(set)
    for k, apis in graph.anchors.items():
        for api in apis:
            if re.search("read|load|analyze|verify", api, re.I):
                direction[k].add("read")
            if re.search("write|savefile|makebackup", api, re.I):
                direction[k].add("write")
    for i in range(3):
        for target in sorted(k for k, d in depth.items() if d == i):
            for caller in sorted(reverse[target]):
                if depth.setdefault(caller, i + 1) == i + 1:
                    direction[caller].update(direction[target])
    helpers = {}
    for key, d in sorted(depth.items()):
        if d > 2 or (not d and not any("CARD_" in a or a == "content_path" or a.startswith("BUP_")
                                       for a in graph.anchors[key])):
            continue
        for target in sorted(graph.calls[key]):
            if target not in depth:
                helpers[target] = min(helpers.get(target, 3), d + 1)
                direction[target].update(direction[key])
    return depth, helpers, direction


def filenames(strings, console):
    for s in sorted(strings):
        if s.startswith("/") or re.search(r"\s+v\d+\.", s, re.I):
            continue
        if console == "dreamcast" and (len(s) > 12 or s.lower().endswith(".bin")):
            continue
        if FILENAME.fullmatch(s) or re.search(r"(?i)^%s_(?:UserProfile|SaveGame)", s):
            yield s
        elif console == "gamecube" and re.fullmatch(r"[A-Z][A-Z_0-9]{3,30}", s):
            for suffix in sorted(t for t in strings if re.fullmatch(r"\.%0?\d*d", t)):
                yield s + suffix
        elif console == "dreamcast" and re.fullmatch(r"[\w-]{1,12}", s) and ("_" in s and s.isupper() or len(s) == 12):
            yield s


def discover(game):
    graph = Graph(game).load()
    depth, helpers, direction = paths(graph)
    nodes = depth | helpers
    io, candidates, accesses, names = [], [], {}, defaultdict(list)
    ordered = defaultdict(set)
    globals_by_path = defaultdict(set)
    all_globals = defaultdict(set)
    for key in sorted(nodes):
        body = graph.read_text(key)
        for name in filenames(graph.strings[key], graph.console):
            names[name].append(key)
        if graph.console == "xbox360":
            for val in re.findall(r"\b0x(8[2-9a-f][\da-f]{6})u\b", body, re.I):
                if val not in graph.calls[key] and val not in graph.sources:
                    all_globals[key].add("0x" + val.lower())
        for val in graph.globals[key]:
            if re.fullmatch("[0-9a-f]{8}", val):
                all_globals[key].add(address(graph.console, int(val, 16)))
        for op, val in re.findall(r"\b(rd|wr)(?:8|16|32|64)\(0x([0-9A-Fa-f]{6,8})[uUlL]*\s*[,)]", body):
            addr = address(graph.console, int(val, 16))
            all_globals[key].add(addr)
            if op == "rd" and "write" in direction[key]:
                globals_by_path["write"].add(addr)
            if op == "wr" and "read" in direction[key]:
                globals_by_path["read"].add(addr)
        if key in graph.anchors and not body:
            continue
        # Skip signature API internals. Their callers carry placement evidence.
        for a in sorted(graph.calls[key] & graph.anchors.keys()):
            if any(re.search(r"XCalculateSignature|XcHMAC", api, re.I) for api in graph.anchors[a]):
                candidates.append(dict(function=key, algorithm="xbox_xcalcsig", evidence=a, mode_c_needed=False))
        if not body:
            if key in graph.names and key not in graph.anchors:
                candidates.extend(dict(function=key, **row) for row in checks("", graph.names[key]))
            continue
        if depth.get(key, 4) <= 1:
            for mode, helper in ordered_helpers(body, key, graph, direction):
                ordered[mode].add(helper)
        io.extend(dict(function=key, **row) for row in buffers(body, graph, graph.calls[key]))
        if rows := access_map(body):
            accesses[key] = rows
        for row in checks(body, graph.names.get(key, key)):
            candidates.append(dict(function=key, **row))
    shared = sorted(ordered["read"] & ordered["write"])
    for key in shared:
        if not graph.calls[key] and not any(c["function"] == key for c in candidates):
            candidates.append(dict(function=key, algorithm="unknown", mode_c_needed=False,
                                   evidence="leaf before write and after read"))
    sections = []
    for item in contracts(graph):
        if "section" in item:
            sections.append(item)
        else:
            io.append(item)
    if sections:
        for path in sorted((graph.game / "src").glob("*/*save*.py")):
            if re.search(rb"(?:zlib|binascii)\.crc32\(", path.read_bytes()):
                candidates.append(dict(algorithm="crc32", evidence=path.name, sections=len(sections),
                                       mode_c_needed=False))
                break
    filenames_found = sorted(names)
    metadata_path = graph.game / "port/game.json"
    metadata = json.loads(metadata_path.read_bytes()) if metadata_path.is_file() else {}
    result = dict(game_id=metadata.get("id", graph.game.name), console=graph.console, target=CONSOLES[graph.console], game=graph.game.name,
                  inputs=dict(graph.counts), hop0_anchors={k: sorted(v) for k, v in graph.anchors.items()},
                  hop1_wrappers=sorted(k for k in depth if depth[k] == 1),
                  hop2_serializers=sorted(k for k in nodes if nodes[k] == 2 and "write" in direction[k]),
                  hop2_deserializers=sorted(k for k in nodes if nodes[k] == 2 and "read" in direction[k]),
                  callers_by_depth=depth, helper_depth=helpers,
                  edges={k: sorted(graph.calls[k] & nodes.keys()) for k in sorted(nodes) if graph.calls[k]},
                  filenames=filenames_found, filename_xrefs=dict(names),
                  extensions=sorted({s.rsplit(".", 1)[1] for s in names if "." in s}),
                  slots=[s for s in filenames_found if SLOT.search(s)] + [x for x in io if "slots" in x],
                  companion_candidates=filenames_found if len(names) > 1 else [],
                  shared_io_helpers=shared, buffers=io, accesses=accesses, checksum_candidates=candidates, sections=sections,
                  global_references={k: sorted(v) for k, v in all_globals.items() if v},
                  persistent_globals=sorted(globals_by_path["write"] & globals_by_path["read"]),
                  mode_c_needed=any(c["mode_c_needed"] for c in candidates))
    return result


def schema_for(result):
    console = result["console"]
    card = console == "gamecube"
    # Activate only offsets explicitly relative to a complete file. Register,
    # payload and section offsets require the later RAM-to-file trace.
    fields = {}
    for rows in result["accesses"].values():
        for row in rows:
            if row["base"].lower() not in {"file_bytes", "save_file", "file_data"}:
                continue
            off, bits = row["offset"], row["bits"]
            endian = "_be" if console in ("saturn", "gamecube", "xbox360", "genesis", "n64") else "_le"
            fields[f"field_{off:x}_{bits}"] = dict(offset=off, type=f"u{bits}" + (endian if bits > 8 else ""))
    path = {"dreamcast": "vmu_save_A1.bin", "saturn": "saturn_backup.bin",
            "gamecube": "mutated.gci"}.get(console, "save.bin")
    fmt = dict(container="gci" if card else "binary_file", fields=fields,
               mount_mode="cli_card_arg" if card else "save_dir", relative_path="save/" + path)
    return dict(schema_version=1, draft=True, game_name=result["game"], game_id=result["game_id"],
                console=console, save_format=fmt, base_saves={}, mutations=[], checksums=[],
                frames=600, timeout_seconds=120,
                exe_cmd=["{exe}", "--headless", "--fixed-clock", "1", "--frames", "{frames}",
                         "--card" if card else "--save-dir", "{save_path}" if card else "{save_dir}"],
                discovery="save_discovery.json", candidate_filenames=result["filenames"],
                candidate_checksums=result["checksum_candidates"])


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--game", type=Path, required=True)
    ap.add_argument("--out", type=Path, default=Path("save-discovery"))
    args = ap.parse_args(argv)
    if not args.game.is_dir():
        ap.error("expected an integration directory")
    result = discover(args.game)
    schema = schema_for(result)
    validate_draft(schema, args.out)
    args.out.mkdir(parents=True, exist_ok=True)
    for name, data in (("save_discovery", result), ("schema", schema)):
        (args.out / (name + ".json")).write_text(json.dumps(data, indent=2, sort_keys=True) + "\n",
                                                 encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
