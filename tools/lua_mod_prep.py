"""Build the Lua adapter only for games with a reviewed design map.

Nearest existing: gc_build.py - links standalone game add-ons without generated design descriptors.
"""
import json
import hashlib
from pathlib import Path
import sys


def bindings(spec, integer):
    low, end = (0x80000000, 0x81800000) if spec["format"] == "dol" else (1, 1 << 32)
    """Map trusted globals to private callback slots, never to guest call arguments."""
    lines = ["static const Binding bindings[] = {"]
    for index, event in enumerate(spec.get("events", {}).values()):
        for key, source in event.get("bindings", {}).items():
            slot = integer(key, 0, 7)
            fields = [f for f in event["fields"].values() if f.get("arg") == slot]
            if event["phase"] == "around" or not fields:
                raise ValueError("invalid callback binding")
            address = integer(source["address"], low, end - 4)
            kind = source["kind"]
            arg = count = offset = width = 0
            if kind in ("base", "pointer"):
                if any("offset" not in f for f in fields):
                    raise ValueError("a bound address requires a field offset")
            elif kind == "index":
                arg = integer(source["argument"], 0, 7)
                count = integer(source["count"], 1, 256)
                integer(address + 4 * count, 0, end)
            elif kind == "previous":
                if event["phase"] != "post":
                    raise ValueError("previous requires a post event")
                width = integer(source.get("width", 2), 1, 4)
                if width == 3:
                    raise ValueError("invalid previous width")
                arg = int(source.get("direct", False) is True)
                offset = integer(source["offset"], 0, 65535)
            else:
                raise ValueError("unknown binding")
            if kind in ("index", "previous") and any("offset" in f or f.get("write") for f in fields):
                raise ValueError("derived values are read-only scalars")
            lines.append(f"    {{{index}, {slot}, B_{kind.upper()}, {address}u, {arg}, {count}, {offset}, {width}}},")
    return "\n".join([*lines, "    {0}", "};", ""])



def prepare(mapping, binary, out, obj, adapter, deps, fmt=None, game_id=None):
    folder = Path(__file__).resolve().parents[1] / "port/addons/lua_mods"
    sys.path[:0] = [str(folder), str(folder.parents[2] / "tools")]
    import extract_design
    import lua_build
    spec = json.loads(mapping.read_text(encoding="utf-8"), object_pairs_hook=extract_design.unique)
    if (fmt and spec["format"] != fmt) or (game_id and spec["game_id"] != game_id):
        raise ValueError("incompatible design map")
    bound = bindings(spec, extract_design.integer)
    mods = out / "mods"
    ref = mods / "reference/design_vanilla.lua"
    header = obj / "mod_design.h"
    extract_design.extract(mapping, binary, ref, header)
    spec["reference_sha256"] = hashlib.sha256(ref.read_bytes()).hexdigest()
    manifest = mods / "design_map.json"
    meta = json.dumps(spec, indent=2) + "\n"
    sample = mapping.with_name("mod.lua")
    script = mods / "mod.lua"
    content = sample.read_bytes() if sample.exists() else b"-- No overrides.\n"
    previous = obj / "sample.sha256"
    if (not script.exists() or (previous.exists() and
            hashlib.sha256(script.read_bytes()).hexdigest() == previous.read_text())):
        script.write_bytes(content)
        previous.write_text(hashlib.sha256(content).hexdigest())
    generated = obj / "mod_bindings.h"
    for p, text in ((generated, bound), (manifest, meta)):
        if not p.exists() or p.read_bytes() != text.encode():
            p.write_bytes(text.encode())
    include, sources = lua_build.sources(out)
    units = [adapter, folder / "addon.c", folder / "mod_vm.c"]
    stamp = max(p.stat().st_mtime for p in [header, generated, *folder.glob("*.h"), *include.glob("*.h")])
    deps.update(dict.fromkeys(units, stamp))
    return units, sources, [f"/I{obj}", f"/I{folder}", f"/I{include}"]


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description="Create MSVC response files for the game build")
    for option in ("map", "binary", "out"):
        parser.add_argument("--" + option, required=True, type=Path)
    args = parser.parse_args()
    repo = Path(__file__).resolve().parents[1]
    targets = {"dc_bin": "port/runtime/dc_lua.c", "saturn_sh2": "port/saturn/sat_lua.c",
               "xbe": "targets/xbox_x86/port/runtime/xbp_lua.c",
               "xex_pe": "targets/xbox360_ppc/port/runtime/xb_lua.c",
               "n64_rom": "targets/n64_mips/port/runtime/n64_lua.c",
               "dol": "targets/gamecube_ppc/port/runtime/gc_lua.c"}
    fmt = json.loads(args.map.read_text(encoding="utf-8"))["format"]
    obj = args.out.resolve() / "mod_obj"
    obj.mkdir(parents=True, exist_ok=True)
    units, sources, flags = prepare(args.map, args.binary, args.out.resolve(), obj, repo / targets[fmt], {}, fmt)
    for name, items in (("flags", ["/DPORT_LUA_MODS", *flags]), ("units", units), ("lua", sources)):
        (obj / (name + ".rsp")).write_text("".join(f'"{p}"\n' for p in items))
