"""Stage Dreamcast SDK candidates without editing the game or its registry.

  py -3.12 port/tools/dc_sdk_pack.py --game GAME/port --roster ROSTER.json --out NEW_DIR
  Add --enable kamui_pace --hz 30 to materialize native_c/manifest.json.
  Repeat --enable for each requested body. B2 bodies use
  --enable display_stop and --enable sofdec_quad.

Nearest existing: libmatch.apply writes names to a workspace. Here the
selected modules must match existing names and leave occupied PCs alone.
"""
import argparse
from collections import defaultdict
import hashlib
import json
from pathlib import Path

from dc_native_c import NativeC, physical, definition
import dc_sdk_exact as exact
from dc_sdk_signatures import DIGESTS, LABELS, SHAPES, fingerprint
import game_config
from gen_port_names import defined_names
import native_c_manifest
import sdk_auto

BODIES = sdk_auto.kit_features.KIT / "sdk/dc_pacer"


def scan(img, entries):
    """Catalog entries only. The catalog sometimes counts code bytes
    excluding pool islands. The verified extents include those islands."""
    names = exact.registry_names(entries)
    matches = defaultdict(list)
    for pc, entry in img.functions.items():
        for key, (name, length, gaps) in SHAPES.items():
            if int(entry["bytes"]) not in (length, length - sum(b - a for a, b in gaps)):
                continue
            got = fingerprint(img, int(pc, 16), length, gaps)
            if not got or got[0] != DIGESTS[key]:
                continue
            # A five-instruction store is insufficient to identify a setter.
            if length == 10 and names.get(pc) != name:
                continue
            slots = dict(zip(LABELS[key], got[1], strict=True))
            matches[key].append(dict(pc=pc, name=name, slots=slots))
    return dict(matches)


def save(path, data):
    path.write_text(json.dumps(data, indent=1) + "\n", encoding="utf-8")


def check_scene(symbols, modules):
    """The simple setter calls the host scene implementation. Without it
    the linker alias could resolve that call back to the setter itself."""
    scenes = {"kamui1_scene", "kamui2_scene"}.intersection(modules)
    if len(scenes) != 1:
        raise ValueError("pacing requires exactly one Kamui scene module")
    if "dc_kamui2_pace" in symbols and "kamui2_scene" not in scenes:
        raise ValueError("the two-word setter requires kamui2_scene")


def materialize(path, matches, enabled, blocked, digest, hz, modules, bodies=BODIES):
    """Emit standalone, SHA-pinned sources in a new package only.
    NativeC performs its normal definition, ABI and registration checks.
    """
    functions, units, bindings = {}, {}, {}
    for key in enabled:
        rows = matches.get(key, [])
        if len(rows) != 1:
            raise ValueError(f"{key}: need exactly one signature hit")
        row = rows[0]
        pc, symbol = row["pc"], "dc_" + key
        if 0 in blocked or physical(pc) in blocked or pc in functions:
            raise ValueError(f"{key}: {pc} occupied")
        source = bodies / (key + ".c")
        if not source.is_file():
            raise ValueError(f"{key}: verified body pending")
        text = source.read_text(encoding="utf-8")
        if not definition(text, symbol):
            raise ValueError(f"{source} must define {symbol}")
        for label, addr in row["slots"].items():
            if not label.startswith("DC_SLOT_") and bindings.setdefault(label, addr) != addr:
                raise ValueError(f"{key}: inconsistent relocation for {label}")
        defines = "".join(f"#define {n} 0x{v:08x}u\n" for n, v in row["slots"].items())
        units[source.name] = defines + text
        functions[pc] = symbol
    setter = bindings.get("FN_KM_SET_WAIT_VSYNC_COUNT")
    for pc, symbol in functions.items():
        if setter and symbol in ("dc_kamui_pace", "dc_kamui2_pace") and physical(pc) != physical(hex(setter)):
            raise ValueError("Ninja initializes a different Kamui setter")
    spec = dict(sha256=digest, functions=functions, sources=sorted(units), defines={"DC_SDK_PACK": 1})
    if any(k not in ("display_stop", "sofdec_quad") for k in enabled):
        check_scene(functions.values(), modules)
        if hz not in (30, 60):
            raise ValueError("pacing requires native --hz 30 or 60")
        spec["tick_rate"] = dict(hz=hz, choices=[v for v in native_c_manifest.RATES if v >= hz])
    native_c_manifest.validate(spec, alignment=2)
    path.mkdir()
    for name, text in units.items():
        (path / name).write_text(text, encoding="utf-8")
    save(path / "manifest.json", spec)
    return spec


def audit(cfg, img, entries, game, output, enabled=(), hz=None):
    sigs = exact.library()
    shared = exact.shared_names(sigs)
    hits = exact.match(img, sigs)
    blocked = exact.exclusions(cfg, exact.roster_sites(game))
    safe = {pc: row for pc, row in hits.items() if 0 not in blocked and physical(pc) not in blocked}
    matches = scan(img, entries)
    digest = hashlib.sha256(img.data).hexdigest()
    modules = [p.stem for p in cfg["sdk"]]
    defined = defined_names(cfg["sources"])
    current = dict(cfg, sdk=list(cfg["sdk"]))
    sdk_auto.extend(current, set(exact.registry_names(entries).values()), defined, log=lambda _: None)
    active = [p.stem for p in current["sdk"]]
    project = json.loads((img.ws / "project.json").read_text(encoding="utf-8"))
    if project.get("binary_sha256", digest).lower() != digest:
        raise ValueError("workspace binary_sha256 does not match the SDK image")
    output.mkdir(parents=True, exist_ok=True)
    if not modules:
        modules, functions = exact.candidates(cfg, entries, safe, blocked, defined)
        plan = dict(sha256=digest, modules=modules, functions=functions)
        save(output / "sdk.json", dict(sdk=[], sdk_auto=dict(exact=plan)))
    report = dict(sha256=digest, variants=len(sigs["variants"]), shared_names=len(shared),
                  exact=len(hits), clean=len(safe), shared_clean=sum(r["name"] in shared for r in safe.values()),
                  excluded=sorted(set(hits) - set(safe)), current_modules=active, signatures=matches,
                  occupied=[r["pc"] for rows in matches.values() for r in rows if physical(r["pc"]) in blocked])
    save(output / "audit.json", report)
    write_matches(output, safe, shared)
    if enabled:
        path = output / "native_c"
        materialize(path, matches, enabled, blocked, digest, hz, active)
        NativeC(cfg.copy(), "on", path / "manifest.json")
    return report


def write_matches(output, safe, shared):
    for start in range(0, len(safe), 399):
        path = output / ("matches.tsv" if not start else f"matches_{start // 399 + 1}.tsv")
        with path.open("w", encoding="utf-8") as f:
            f.write("pc\tname\tshared\tevidence\tsource\n")
            for pc, row in sorted(safe.items())[start:start + 399]:
                f.write(f"{pc}\t{row['name']}\t{int(row['name'] in shared)}\t{row['evidence']}\t{row['source']}\n")


def bind_prototypes(entries, native):
    """Only fill missing/machine placeholder ABI rows in a selected pack.
    Older library registries give njInitSystem zero parameters instead of
    R4-R6. Never rewrite user prototypes or the on-disk registry.
    """
    arguments = {"ninja_system": "u32 mode, s32 frame, u32 count",
                 "kamui_pace": "s32 count", "kamui2_pace": "s32 count",
                 "ninja_frame": "void", "kamui_vblank": "void",
                 "display_stop": "void", "sofdec_quad": "u32 quad, s32 stretch"}
    for pc, symbol in native.functions.items():
        key = symbol.removeprefix("dc_")
        if key not in arguments or symbol != "dc_" + key:
            continue
        name = SHAPES[key][0]
        row = entries.get(pc)
        if row and (row.get("machine") != "dclib" or row["proto"] != f"u32 {name}(void)"):
            continue
        entries[pc] = {"machine": "dclib", "proto": f"u32 {name}({arguments[key]})"}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", required=True, type=Path)
    parser.add_argument("--roster", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--enable", action="append", choices=SHAPES, default=[])
    parser.add_argument("--hz", type=int, choices=(30, 60))
    args = parser.parse_args()
    cfg = game_config.load(args.game)
    roster = json.loads(args.roster.read_text(encoding="utf-8"))
    game, = [g for g in roster["games"] if g["console"] == "DreamCast"
             and Path(g["folder"]).name == cfg["dir"].parent.name]
    lib = exact.matcher()
    img = lib.xmatch.Image(cfg["decomp"])
    report = audit(cfg, img, lib.registry(img.ws), game, args.out, args.enable, args.hz)
    print(f"{game['id']}: {report['clean']} unoccupied exact matches -> {args.out}")


if __name__ == "__main__":
    main()
