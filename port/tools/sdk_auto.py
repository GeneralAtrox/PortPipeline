"""Kit SDK modules a game gets without a hand step: every port/sdk module whose header says "Needs from the game's
headers: none." and defines a function the game's registry names (the library matcher's names count:
targets/dreamcast_sh4/tools/libmatch.py). gen_port.py adds them to game.json "sdk" for the build; game.json is not
written, and a module the game's own "sources" define a name of is left out (the game's own definition wins).

A module whose header also says "Needs kit modules: M[, M]." brings those modules with it (adxf reads through gdfs),
whether it was added here or listed by hand in game.json "sdk" (shc_long and shc_rt bring shc_move, where their block
moves live; hand_deps).
The library types such a module names (GDFS, ADXF, SdkProc ...) come from the game's headers when they declare them,
else from port/sdk/sdk_types.h, which gen_port.py writes into game.h (type_lines) with the prototypes of the
added modules' functions the registry does not name.

A module whose header also says "Takes over the game's library only with: NAME[, NAME]." is added only when the
registry names all of those too: the module's functions replace the game's by name, and when the game's own copy of
the library's set-up (gdfs: gdFsInit) stays translated C, the game's state and the module's split (Crazy Taxi and
Hydro Thunder, 2026-12-07: the game's gdFsInit asked the boot ROM's GD-ROM calls, then its wait read the kit's
Gd_FsGetHandleStatus, whose "done" is the game's "busy", and spun for ever). The game's own library then runs whole,
through the boot ROM's calls (runtime/bios_gd.c). A module that needs such a module is left out with it.

A module whose header also says "Needs game.json: KEY[, KEY]." is added only when game.json has those keys (sy_sys:
"console", which AutoOnboard fills from a Europe-only disc's IP.BIN area, onboard_dc_entry.console_on). A module that
needs types or constants from the game's headers stays a person's choice in game.json "sdk": its prototypes name the
game's types, so a registry that does not declare them (plain u32 / void * rows from the matcher) would not compile
against it.

game.json "sdk_auto": false adds none of them (the modules a listed one needs still come). A module listed by hand in
"sdk" is never added again or replaced. "sdk_auto": {"fid": "FILE"} also names library functions the registry does not,
from tools/sdk_classify.py's table of Ghidra Function ID matches (bind_fid), so the modules already chosen take them over.

sdk_auto.exact accepts the module and PC selection from dc_sdk_pack.py. select rechecks it before code generation.

Nearest existing: kit_features.py - lists every module's names for gap reports, chooses nothing; game_config.load -
reads game.json "sdk" as written (and is at its 400-line cap).
"""
import csv
import pathlib
import re
import sys

import kit_features

NONE = re.compile(r"Needs from the game's headers:\s*none\.", re.I)
KEYS = re.compile(r"Needs game\.json:\s*([\w, ]+)\.")
MODS = re.compile(r"Needs kit modules?:\s*([\w, ]+)\.")
WITH = re.compile(r"Takes over the game's library only with:\s*([\w, ]+)\.")
TYPEDEF = re.compile(r"typedef\b[^;{]*?\b(\w+)\s*(?:\)\s*\([^;]*\))?\s*;")
TYPES_H = "sdk_types.h"


def config(value, game_dir, error):
    """Default auto, disabled, a relative fid table, or a SHA-pinned exact module selection."""
    if value is None or isinstance(value, bool):
        return value is not False
    if isinstance(value, dict) and set(value) == {"exact"}:
        plan = value["exact"]
        if (isinstance(plan, dict) and set(plan) == {"sha256", "modules", "functions"}
                and isinstance(plan["modules"], list) and isinstance(plan["functions"], dict)):
            return value
        raise error("game.json sdk_auto.exact requires sha256, modules and functions from dc_sdk_pack.py")
    if isinstance(value, dict) and set(value) == {"fid"} and isinstance(value["fid"], str):
        f = (pathlib.Path(game_dir) / value["fid"]).resolve()
        if f.is_file():
            return {"fid": f}
    raise error(f"game.json sdk_auto: {value!r} (true, false, or {{\"fid\": \"FILE\"}}: tools/sdk_classify.py's classify.tsv)")


def fid_names(cfg):
    """{address: name} of the certain matches in the table game.json sdk_auto "fid" gives; {} without one."""
    table = cfg["sdk_auto"].get("fid") if isinstance(cfg.get("sdk_auto"), dict) else None
    if not table:
        return {}
    with open(table, encoding="utf-8", newline="") as f:
        return {r["addr"]: r["fid_names"].removeprefix("_") for r in csv.DictReader(f, delimiter="\t")
                if r["status"] == "match" and re.fullmatch(r"\w+", r["fid_names"])}


def bind_fid(cfg, registry, names, log=print):
    """Names, from the table game.json sdk_auto "fid" gives, the functions of the chosen kit modules the registry leaves
    unnamed: one certain match, a name no registry function has and no second address claims. A module's functions share
    its state, so every one the table finds is bound, translated C or not. Returns {addr: name}."""
    if not isinstance(cfg.get("sdk_auto"), dict):
        return {}
    protos = {n: p for m in cfg["sdk"] for n, p in module_protos(pathlib.Path(m).stem, pathlib.Path(m).parent.parent)}
    found = {}
    for addr, name in fid_names(cfg).items():
        if name in protos and name not in names:
            found.setdefault(name, []).append(addr)
    out = {a[0]: n for n, a in sorted(found.items()) if len(a) == 1 and a[0] not in registry.functions}
    for addr, name in out.items():
        registry.functions[addr] = {"proto": protos[name].rstrip(";"), "machine": "dclib", "tier": "fid"}
        names.add(name)
    log(f"gen_port: Function ID names {len(out)} function(s) of the chosen kit modules: {', '.join(sorted(out.values()))}")
    return out


def guest_initializers(cfg):
    """Prefer guest setup when available. Native-only ports keep their SDK fallbacks."""
    names = {"syHwInit2"}  # Shinobi sets up the guest G2 DMA driver.
    if {"kamui1_misc", "kamui_hw"} <= {p.stem for p in cfg["sdk"]}:
        # The low-level driver needs the guest to register its interrupt handler.
        # Kamui 2 has its own display-mode implementation and clock.
        names.update(("kmInitDevice", "kmSetDisplayMode"))
    return names


def guest_adxt(cfg, names, defined_by_game, log=print):
    """Keep ADXT handles in one implementation while allowing the same module to supply Sofdec."""
    module = next((p for p in cfg["sdk"] if p.stem == "adx_mw"), None)
    if module is None:
        return False
    native = {n for n, _ in module_protos(module.stem, module.parent.parent) if n.startswith("ADXT_")}
    starts = {n for n in names if n.startswith("ADXT_Start")}
    if {"ADXT_Create", "ADXT_StartFname"} <= names and starts <= native and not native & defined_by_game:
        return False
    log("gen_port: keeping guest ADXT: the SDK needs ADXT_Create and its file start together")
    return True


SHAPE_ROWS = {"fiber_jump": "guest_fiber_jump", "thread switch": "guest_ctx_switch",
              "thread switch_b": "guest_ctx_switch_b", "thread switch_irq": "guest_ctx_switch_irq"}


def bind_rf_jump(cfg, registry, names, log=print):
    """Bind the RF jump and the thread switches a fresh library registry names by their code (libshape.py), when
    rebuilding an older one. An address or a name the registry already has is never taken.

    The thread switches share guest_ctx.c's state, so they are bound together or not at all. A registry from before
    the interrupt switch had a shape leaves that one translated C, which rewrites an interrupt frame the port does not
    have: it switched nothing, and Lodoss EU's first movie waited for ever (2026-12-26)."""
    if not cfg.get("translator_c") or set(SHAPE_ROWS.values()) <= names:
        return
    from core import xmatch
    target_tools = str(kit_features.KIT.parent / "targets" / "dreamcast_sh4" / "tools")
    if target_tools not in sys.path:
        sys.path.insert(0, target_tools)
    import libshape
    rows = {addr: (proto, SHAPE_ROWS[kind]) for addr, (proto, kind) in libshape.find(xmatch.Image(cfg["decomp"])).items()
            if kind in SHAPE_ROWS}

    def bound(addr, name):
        row = registry.functions.get(addr)
        return row is not None and re.search(rf"\b{name}\s*\(", row["proto"]) is not None

    def free(addr, name):
        return addr not in registry.functions and name not in names

    threads = {addr: name for addr, (_, name) in rows.items() if name != "guest_fiber_jump"}
    taken = [addr for addr, name in threads.items() if not bound(addr, name) and not free(addr, name)]
    if taken:
        log(f"gen_port: thread switches not bound by shape: the registry names {', '.join(taken)} otherwise, or has "
            "the kit's name at another address")
    for addr, (proto, name) in rows.items():
        if free(addr, name) and not (taken and addr in threads):
            registry.functions[addr] = {"proto": proto, "machine": "dclib", "tier": "shape"}
            names.add(name)
            log(f"gen_port: {addr} bound by its shape: {name}")


def bind_disc_ranges(cfg, registry):
    """Older library matches named these APIs before the kit provided their prototypes."""
    names = {"adxf": ["ADXF_GetFileRange"], "gdfs": ["gdFsOpenRange", "gdFsGetDirInfo", "gdFsEntryRdEndFunc"],
             "kamui1_scene": ["kmRenderTexture"],
             "kamui1_misc": ["kmSetWaitVsyncCallback"], "kamui1_tex": ["njCreateTextureSurface"]}
    replacements = {}
    for module in cfg["sdk"]:
        for name in names.get(module.stem, []):
            proto = dict(module_protos(module.stem, module.parent.parent))[name]
            replacements[f"u32 {name}(void)"] = proto.rstrip(";")
    for row in registry.functions.values():
        if row.get("machine") == "dclib" and row["proto"] in replacements:
            row["proto"] = replacements[row["proto"]]


def kit_types(kit=kit_features.KIT):
    """The type names port/sdk/sdk_types.h declares."""
    f = pathlib.Path(kit) / "sdk" / TYPES_H
    return [m.group(1) for m in TYPEDEF.finditer(f.read_text(encoding="utf-8"))] if f.is_file() else []


def declared_types(include):
    """The type names the game's readable headers declare (every .h under the include folder)."""
    out = set()
    for h in pathlib.Path(include).rglob("*.h"):
        text = re.sub(r"/\*.*?\*/", "", h.read_text(encoding="utf-8", errors="replace"), flags=re.S)
        while "{" in text:
            flat = re.sub(r"\{[^{}]*\}", " ", text)
            if flat == text:
                break
            text = flat
        out |= {m.group(1) for m in TYPEDEF.finditer(text)}
    return out


def module_protos(mod, kit=kit_features.KIT):
    """[(name, prototype)] of the functions a kit SDK module defines."""
    text = re.sub(r"/\*.*?\*/", "", (pathlib.Path(kit) / "sdk" / f"{mod}.c").read_text(encoding="utf-8", errors="replace"),
                  flags=re.S)
    return [(m.group(1), " ".join(m.group(0).rsplit("{", 1)[0].split()) + ";") for m in kit_features.DEF.finditer(text)]


def type_lines(game_h, include, added=(), kit=kit_features.KIT):
    """The lines of sdk_types.h for game.h: each typedef the game's headers do not declare (all of them when a module
    was added here, else those a prototype of game_h uses), then the guarded constants, then the prototype of each
    function an added module defines that game_h does not declare (adxf calls gdFsOpen, which a matcher may leave
    unnamed); none when the game needs none (a game with its own SDK headers)."""
    f = pathlib.Path(kit) / "sdk" / TYPES_H
    if not f.is_file():
        return []
    have, lines, out = declared_types(include), f.read_text(encoding="utf-8").splitlines(), []
    for ln in lines:
        m = TYPEDEF.match(ln)
        if m and m.group(1) not in have and (added or re.search(rf"\b{m.group(1)}\b", game_h)):
            out.append(ln)
    protos = [p for m in added for n, p in module_protos(m, kit) if not re.search(rf"\b{n}\s*\(", game_h)]
    if not out and not protos:
        return []
    consts = [ln for ln in lines if ln.startswith("#")] if out else []
    return [f"/* Library types and functions the game's headers do not declare: port/sdk/{TYPES_H} and the added kit "
            "modules (sdk_auto.type_lines). */", *out, *consts, *protos]


def auto_modules(kit=kit_features.KIT):
    """{module: ([names], [game.json keys it needs], [kit modules it needs], [names the registry must have])} of the
    modules that need nothing from the game's headers."""
    mods = kit_features.features(kit)["modules"]
    out = {}
    for m, names in mods.items():
        head = (pathlib.Path(kit) / "sdk" / f"{m}.c").read_text(encoding="utf-8", errors="replace")[:4000]
        if NONE.search(head):
            k = KEYS.search(head)
            d, w = MODS.search(head), WITH.search(" ".join(head.replace("*", " ").split()))
            out[m] = (names, [x.strip() for x in k.group(1).split(",")] if k else [],
                      [x.strip() for x in d.group(1).split(",")] if d else [],
                      [x.strip() for x in w.group(1).split(",")] if w else [])
    return out


def hand_deps(cfg, kit=kit_features.KIT):
    """Adds to cfg["sdk"] the kit modules a module listed there names in "Needs kit modules:" (and theirs). They are not
    "added" modules (no sdk_types.h lines for them): the game's build gets the same functions it had before they moved."""
    have = {pathlib.Path(p).stem for p in cfg["sdk"]}
    i = 0
    while i < len(cfg["sdk"]):
        f, i = pathlib.Path(cfg["sdk"][i]), i + 1
        d = MODS.search(" ".join(f.read_text(encoding="utf-8", errors="replace")[:4000].replace("*", " ").split())) \
            if f.is_file() else None
        for x in [x.strip() for x in d.group(1).split(",")] if d else []:
            if x not in have and (pathlib.Path(kit) / "sdk" / f"{x}.c").is_file():
                cfg["sdk"].append(pathlib.Path(kit) / "sdk" / f"{x}.c")  # its own needs: the loop reaches it too
                have.add(x)


def extend(cfg, names, defined_by_game, log=print, kit=kit_features.KIT):
    """Adds to cfg["sdk"] (module paths) each auto module that defines one of names (the registry's) and none of
    defined_by_game (the game's own sources), after the modules the listed ones need (hand_deps). Returns the modules
    added."""
    hand_deps(cfg, kit)
    if cfg.get("sdk_auto") is False:
        return []
    have = {pathlib.Path(p).stem for p in cfg["sdk"]}
    added, mods = [], auto_modules(kit)

    def unnamed(x):  # the set-up names a module (or one it needs) takes over the library only with, unnamed here
        return [n for n in mods.get(x, ((), (), (), ()))[3] if n not in names] + [
            n for d in mods.get(x, ((), (), (), ()))[2] if d not in have for n in unnamed(d)]

    for m, (mine, keys, deps, _) in sorted(mods.items()):
        hits = sorted(set(mine) & set(names))
        if m in have or not hits or set(mine) & set(defined_by_game):
            continue
        if any(not cfg.get(k) for k in keys):
            log(f"gen_port: kit SDK module {m} not added for {', '.join(hits)}: game.json has no {', '.join(keys)}")
            continue
        if unnamed(m):
            log(f"gen_port: kit SDK module {m} not added for {', '.join(hits[:4])}{' ...' if len(hits) > 4 else ''}: "
                f"the registry does not name {', '.join(unnamed(m))}, so the game's own library runs whole (its "
                "set-up stays the game's)")
            continue
        for x in [m, *deps]:
            if x in have:
                continue
            cfg["sdk"].append(pathlib.Path(kit) / "sdk" / f"{x}.c")
            have.add(x)
            added.append(x)
            log(f"gen_port: kit SDK module {x} added for {', '.join(hits) if x == m else m} (it needs nothing from the "
                "game's headers)")
    return added


def bind_pack(registry, native):
    if native.spec.get("defines", {}).get("DC_SDK_PACK"):
        from dc_sdk_pack import bind_prototypes
        bind_prototypes(registry.functions, native)


def select(cfg, registry, native, names, defined):
    if isinstance(cfg["sdk_auto"], dict) and "exact" in cfg["sdk_auto"]:
        from dc_sdk_exact import apply
        added = apply(cfg, registry, native, defined)
    else:
        added = extend(cfg, names, defined)
    if native.spec.get("defines", {}).get("DC_SDK_PACK") and "tick_rate" in native.spec:
        from dc_sdk_pack import check_scene
        check_scene(native.functions.values(), [p.stem for p in cfg["sdk"]])
    return added
