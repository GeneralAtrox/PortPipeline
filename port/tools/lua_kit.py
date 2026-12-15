"""Optional reviewed descriptor integration for MSVC kits.
Nearest existing: gc_lua.prepare - GameCube has a separate third-party compiler batch and ABI.
Use PORT_LUA_MAP and PORT_LUA_IMAGE to select the reviewed map and the local image it describes.
"""
import json
import os
import re
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
ADAPTER = {"dc_bin": "port/runtime/dc_lua.c", "saturn_sh2": "port/saturn/sat_lua.c",
           "xbe": "targets/xbox_x86/port/runtime/xbp_lua.c",
           "xex_pe": "targets/xbox360_ppc/port/runtime/xb_lua.c",
           "n64_rom": "targets/n64_mips/port/runtime/n64_lua.c"}


def update(p, text):
    if not p.exists() or p.read_text() != text:
        p.write_text(text, encoding="utf-8")


def configure(fmt, out, sources, flags, binary=None, game=None):
    obj = out / "mod_obj"
    mapping = os.getenv("PORT_LUA_MAP")
    if not mapping and game:
        candidate = game / "addons/lua_mods/design_map.json"
        if candidate.is_file():
            mapping = candidate
    config = obj / "active.txt"
    if not mapping:
        if not config.exists():
            return 0
        update(config, "disabled")
        return config.stat().st_mtime
    sys.path.insert(0, str(ROOT / "tools"))
    import lua_mod_prep
    obj.mkdir(exist_ok=True, parents=True)
    image = os.getenv("PORT_LUA_IMAGE") or binary
    if not image:
        raise ValueError("PORT_LUA_IMAGE must name the reviewed local binary")
    adapter = ROOT / ADAPTER[fmt]
    deps = {}
    units, third_party, options = lua_mod_prep.prepare(Path(mapping), Path(image), out, obj, adapter, deps, fmt)
    flags.extend(["/DPORT_LUA_MODS", *options])
    # Private wrapper names avoid cl /Fo collisions. Keep /W4 on the kit.
    for source in third_party:
        unit = obj / ("lua_vendor_"+source.name)
        update(unit, '#pragma warning(push, 1)\n#pragma warning(disable:4701 4702 4703)\n#ifndef _CRT_SECURE_NO_WARNINGS\n#define _CRT_SECURE_NO_WARNINGS 1\n#endif\n'
               f'#include "{source.as_posix()}"\n#pragma warning(pop)\n')
        sources.append(unit)
    for unit in units:
        if unit != adapter or fmt in ("xbe", "xex_pe"):
            sources.append(unit)
    update(config, fmt)
    return max(config.stat().st_mtime, *deps.values())


def dc_sites(mapping, gen, output):
    """Wrap the selected retail entry points before CMake creates txc/readable."""
    sys.path.insert(0, str(ROOT / "targets/dreamcast_sh4/tools"))
    import hook_sites
    sites = []
    for ev in json.loads(mapping.read_text(encoding="utf-8")).get("events", {}).values():
        address = ev["address"]
        sites.append(f"{int(address, 0) if isinstance(address, str) else address:08x}")
    cm = gen / "port_files.cmake"
    files = cm.read_text(encoding="utf-8")
    dest = output / "dc_mod_sites"
    dest.mkdir(exist_ok=True)
    if "# Dreamcast hook sites\n" in files:
        # Register the kit's existing sites too. Their retail definitions must
        # be wrapped once, even where two addons share an entry point.
        original, addons = files.split("# Dreamcast hook sites\n", 1)
        existing = (gen / "sites/sites.c").read_text()
        sites.extend(re.findall(r"\{0x([0-9a-f]{8})u,", existing))
        files = (gen / "sites/retail.cmake").read_text() + addons.replace(
            (gen / "sites/sites.c").as_posix(), (dest / "sites.c").as_posix())
    elif sites:
        files += f'\nlist(APPEND PORT_GAME_SOURCES "{(dest / "sites.c").as_posix()}")\n'
    sites = sorted(set(sites))
    if sites:
        targets = {}
        for path in gen.glob("dispatch_*.c"):
            targets.update(re.findall(r'\{0x(\w+)u, \(PortFn\)\w+, "(\w+)"', path.read_text(encoding="utf-8")))
        for slot, addr in enumerate(sites):
            found = set(re.findall(rf'^  "([^"]+/(?:tx_)?{addr}\.c)"$', files, re.M))
            if len(found) != 1 or addr not in targets:
                raise ValueError(f"{addr}: no unique compiled DC entry")
            src = Path(found.pop())
            body, _ = hook_sites.site(src.read_text(encoding="utf-8"), targets[addr], addr, slot)
            update(dest / src.name, body)
            files = files.replace(f'"{src.as_posix()}"', f'"{(dest / src.name).as_posix()}"')
        header = ROOT / "port/runtime/dc_hook.h"
        update(dest / "dc_sites.h", f'#pragma once\n#include "{header.as_posix()}"\n'
               f'extern DcHookSite dc_sites[{len(sites)}];\n')
        rows = "".join(f"    {{0x{a}u, 0}},\n" for a in sites)
        update(dest / "sites.c", '#include "dc_sites.h"\nDcHookSite dc_sites[] = {\n'+rows+'};\n')
    update(output / "lua_files.cmake", files)
    return len(sites)


if __name__ == "__main__":
    output = Path(sys.argv[1]).resolve()
    sources, flags = [], []
    configure("dc_bin", output, sources, flags)
    if dc_sites(Path(os.environ["PORT_LUA_MAP"]), Path(sys.argv[2]).resolve(), output):
        flags.append(f"/I{output / 'dc_mod_sites'}")
        sources.append(output / "dc_mod_sites/register.c")
        update(sources[-1], '#include "dc_sites.h"\nint dc_mod_sites(void) { return dc_hook_sites(dc_sites, sizeof dc_sites / sizeof *dc_sites); }\n')
    else:
        sources.append(output / "dc_mod_sites/register.c")
        update(sources[-1], 'int dc_mod_sites(void) { return 1; }\n')
    update(output / "lua_sources.cmake", "target_sources(port PRIVATE " +
           " ".join(f'"{s.as_posix()}"' for s in sources) + ")\n"
           'target_compile_definitions(port PRIVATE PORT_LUA_MODS)\n'
           'target_include_directories(port PRIVATE ' +
           " ".join(f'"{Path(f[2:]).as_posix()}"' for f in flags if f.startswith("/I")) + ")\n")
