"""GameCube map selection and dependencies.
Nearest existing: lua_mod_prep - shared build lacks GameCube project lookup.
"""
from pathlib import Path
import os
import sys


def prepare(kit, repo, runtime, deps):
    folder = repo / "port/addons/lua_mods"
    config = kit.obj / "gc_mod_config.h"
    mapping = Path(os.environ["PORT_LUA_MAP"]) if os.getenv("PORT_LUA_MAP") else None
    if kit.game and not mapping:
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
    import lua_mod_prep
    return lua_mod_prep.prepare(mapping, kit.ws.binary, kit.out, kit.obj, runtime / "gc_lua.c",
                                deps, "dol", kit.gj["id"])
