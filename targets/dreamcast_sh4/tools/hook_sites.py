"""Attach address-only hook sites to a generated Dreamcast build.

Called after gen_port. The dispatch table, txcall, readable callers, function
values and original workspace are untouched. Each selected definition gets
a private retail entry and a public entry with the same C ABI in one unit.
The translator's wrapper, not the registry, defines its actual return ABI.
"""
import json
from pathlib import Path
import re


def put(path, text):
    if not path.exists() or path.read_text(encoding="utf-8") != text:
        path.write_text(text, encoding="utf-8")


def site(text, name, addr, slot):
    # Accept plain C entry signatures only. Refuse rather than guess about
    # function pointers, variadic calls, array decay or an ambiguous definition.
    pattern = rf"^([\w \t*]+?)\b{name}\s*\(([\w\s,*]*)\)\s*(?=\{{)"
    matches = list(re.finditer(pattern, text, re.M))
    if len(matches) != 1:
        raise ValueError(f"{addr}: expected one definition of {name}")
    match = matches[0]
    ret, params = (" ".join(v.split()) for v in match.groups())
    args = [] if params == "void" else [re.search(r"\b(\w+)$", p)[1] for p in params.split(",")]
    orig = f"{name}_Retail"
    decl = f"{ret} {orig}({params});"
    prefix = "return " if ret != "void" else ""
    save = f"{ret} dc_result = " if prefix else ""
    call = "(" + ", ".join(args) + ");"
    body = text[:match.start()] + match[0].replace(name, orig, 1) + text[match.end():]
    # The readable library has no kit include path. Its generated header
    # includes neither game.h nor the translator's runtime types.
    body += f"""
#include "dc_sites.h"
{ret} {name}({params})
{{
    DcHookSite *dc_site = &dc_sites[{slot}];
    if (!dc_site->head) {{ {prefix}{orig}{call} {"" if prefix else "return; "} }}
    typedef {ret} (*DcTyped)({params});
    DcTyped dc_around = (DcTyped)dc_hook_enter(dc_site);
    {save}(dc_around ? dc_around : {orig}){call}
    dc_hook_leave(dc_site);
"""
    if prefix:
        body += "    return dc_result;\n"
    body += "}\n"
    return body, decl


def restore(gen):
    """Put the retail file list back, as gen_port.py leaves it, so a rerun of it can be compared (generate stages it again)."""
    cm, original = Path(gen) / "port_files.cmake", Path(gen) / "sites" / "retail.cmake"
    if original.exists() and "# Dreamcast hook sites\n" in cm.read_text(encoding="utf-8"):
        put(cm, original.read_text(encoding="utf-8"))


def generate(game, gen):
    game, gen = Path(game), Path(gen)
    folder = game / "addons"
    sites = sorted(json.loads((folder / "hook_sites.json").read_text()))
    if not sites or len(sites) != len(set(sites)) or any(not re.fullmatch("[0-9a-f]{8}", a) for a in sites):
        raise ValueError("expected distinct 8-digit guest addresses")
    targets = {}
    for path in gen.glob("dispatch_*.c"):
        targets.update(re.findall(r'\{0x(\w+)u, \(PortFn\)\w+, "(\w+)"', path.read_text(encoding="utf-8")))
    cm = gen / "port_files.cmake"
    files = cm.read_text(encoding="utf-8")
    dest = gen / "sites"
    dest.mkdir(exist_ok=True)
    # The kit may reuse the whole-game output on a cache hit. Never wrap a
    # previously staged copy, even if the set of sites has changed.
    original = dest / "retail.cmake"
    marker = "# Dreamcast hook sites\n"
    if marker in files:
        files = original.read_text(encoding="utf-8")
    else:
        put(original, files)
    decls = ["#pragma once", '#include "dc_sites.h"']
    rows = ['#include "dc_sites.h"', "DcHookSite dc_sites[] = {"]
    for slot, addr in enumerate(sites):
        found = re.findall(rf'^  "([^"]+/(?:tx_)?{addr}\.c)"$', files, re.M)
        found = sorted(set(found))  # no-PCH list repeats the same path
        if len(found) != 1 or addr not in targets:
            raise ValueError(f"{addr}: expected one compiled guest entry")
        src = Path(found[0])
        modified = dest / src.name
        body, decl = site(src.read_text(encoding="utf-8"), targets[addr], addr, slot)
        put(modified, body)
        files = files.replace(f'"{found[0]}"', f'"{modified.as_posix()}"')
        decls.append(decl)
        rows.append(f"    {{0x{addr}u, 0}},")
    header = Path(__file__).resolve().parents[3] / "port/runtime/dc_hook.h"
    put(gen / "include/dc_sites.h", f'#pragma once\n#include "{header.as_posix()}"\n'
        f"extern DcHookSite dc_sites[{len(sites)}];\n")
    put(gen / "include/dc_retail.h", "\n".join(decls) + "\n")
    put(dest / "sites.c", "\n".join(rows + ["};", ""]))
    sources = [dest / "sites.c", *sorted(folder.rglob("*.c"))]
    files += marker + "list(APPEND PORT_GAME_SOURCES\n" + "".join(f'  "{p.as_posix()}"\n' for p in sources) + ")\n"
    put(cm, files)
    print(f"dc: {len(sites)} address-only hook sites, {len(sources)-1} add-on sources")
