"""Build the Lua adapter only for games with a reviewed design map.

Nearest existing: gc_build.py - links standalone game add-ons without generated design descriptors.
"""
import json
import shutil
import sys


def bindings(spec, integer):
    """Map trusted globals to private callback slots, never to guest call arguments."""
    lines = ["static const Binding bindings[] = {"]
    for index, event in enumerate(spec.get("events", {}).values()):
        for key, source in event.get("bindings", {}).items():
            slot = integer(key, 0, 7)
            fields = [f for f in event["fields"].values() if f.get("arg") == slot]
            if event["phase"] == "around" or not fields:
                raise ValueError("invalid callback binding")
            address = integer(source["address"], 0x80000000, 0x817ffffc)
            kind = source["kind"]
            arg = count = offset = 0
            if kind in ("base", "pointer"):
                if any("offset" not in f for f in fields):
                    raise ValueError("a bound address requires a field offset")
            elif kind == "index":
                arg = integer(source["argument"], 0, 7)
                count = integer(source["count"], 1, 256)
                integer(address + 4 * count, 0, 0x81800000)
            elif kind == "previous":
                if event["phase"] != "post":
                    raise ValueError("previous requires a post event")
                offset = integer(source["offset"], 0, 65535)
            else:
                raise ValueError("unknown binding")
            if kind in ("index", "previous") and any("offset" in f or f.get("write") for f in fields):
                raise ValueError("derived values are read-only scalars")
            lines.append(f"    {{{index}, {slot}, B_{kind.upper()}, {address}u, {arg}, {count}, {offset}}},")
    return "\n".join([*lines, "    {0}", "};", ""])


def prepare(kit, repo, runtime, deps):
    folder = repo / "port/addons/lua_mods"
    config = kit.obj / "gc_mod_config.h"
    mapping = None
    if kit.game:
        for root in (kit.game, repo / "Integrations/GameCube" / kit.game.parent.name / "port"):
            candidate = root / "addons/lua_mods/design_map.json"
            if candidate.is_file():
                mapping = candidate
                break
    text = "#define GC_LUA_MODS 1\n" if mapping else "/* No design map. */\n"
    if not config.exists() or config.read_text() != text:
        config.write_text(text)
    for unit in ("gc_main.c", "gc_card.c", "console_gc.c"):
        deps[runtime / unit] = config.stat().st_mtime
    flags = [f"/I{kit.obj}"]
    if not mapping:
        return [], [], flags
    sys.path[:0] = [str(folder), str(repo / "tools")]
    import extract_design
    import lua_build
    spec = json.loads(mapping.read_text(encoding="utf-8"))
    if spec["format"] != "dol" or spec["game_id"] != kit.gj["id"]:
        raise ValueError("incompatible GameCube design map")
    header = kit.obj / "gc_design.h"
    mods = kit.out / "mods"
    extract_design.extract(mapping, kit.ws.binary, mods / "reference/design_vanilla.lua", header)
    bound = kit.obj / "gc_bindings.h"
    text = bindings(spec, extract_design.integer)
    if not bound.exists() or bound.read_text() != text:
        bound.write_text(text)
    sample = mapping.with_name("mod.lua")
    if sample.exists() and not (mods / "mod.lua").exists():
        shutil.copyfile(sample, mods / "mod.lua")
    include, third_party = lua_build.sources(kit.out)
    units = [runtime / "gc_lua.c", folder / "addon.c", folder / "mod_vm.c"]
    stamp = max(p.stat().st_mtime for p in [header, bound, *folder.glob("*.h"), *include.glob("*.h")])
    for unit in units:
        deps[unit] = stamp
    return units, third_party, flags + [f"/I{folder}", f"/I{include}"]
