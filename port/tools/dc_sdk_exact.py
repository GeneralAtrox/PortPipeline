"""Opt-in Dreamcast SDK selection for sdk_auto.exact.

Nearest existing: sdk_auto.extend selects modules by registry name. A staged
selection additionally requires independent full-length evidence for every
registry function the module (including dependencies) would take over.
"""
from collections import defaultdict
from hashlib import sha256
import json
from pathlib import Path
import re
import sys

from dc_native_c import physical
from dc_registrations import registrations
from gen_port_names import defined_names
import native_c_manifest
import sdk_auto

ROOT = Path(__file__).resolve().parents[2]
TARGET = ROOT / "targets/dreamcast_sh4"


def matcher():
    for path in (ROOT, TARGET / "tools"):
        if str(path) not in sys.path:
            sys.path.insert(0, str(path))
    import libmatch
    return libmatch


def library():
    return json.loads((TARGET / "data/library_signatures.json").read_text(encoding="utf-8"))


def shared_names(sigs):
    images = defaultdict(set)
    for variant in sigs["variants"]:
        images[variant["name"]].add(variant["source"])
    return {name for name, sources in images.items() if len(sources) > 1}


def match(img, sigs):
    lib = matcher()
    title = lib.liborder.game_of(lib.label(img.ws))
    # No order propagation, approximate matches or self votes.
    result = lib.match(img, sigs, leave_out=title, leave_own=True, level=1)
    return {pc: dict(name=row["name"], evidence=row["tier"], source=row["variant"]["source"])
            for pc, row in result["named"].items() if row["tier"] in ("unique", "calls")}


def roster_sites(game):
    sites = set(game.get("hooked_addresses", []))
    sites.update(game.get("native_c_done_addresses", []))
    for row in game.get("binary_patches", []):
        sites.update(row.get("functions", []))
    for row in game.get("decomp_needed_features", []):
        sites.update(row.get("addresses", []))
    return sites


def exclusions(cfg, extra=()):
    hooks, patches = registrations(cfg)
    pcs = [*extra, *hooks, *patches, *cfg.get("hardware", {}), *cfg.get("not_code", ())]
    for path in (Path(cfg["dir"]) / "native_c").glob("manifest*.json"):
        pcs.extend(native_c_manifest.load(path, alignment=2, check_sources=False)["functions"])
    # Unknown typed destinations and wildcard observers can own any function.
    blocked = {physical(pc) for pc in pcs if pc}
    if None in hooks:
        blocked.add(0)
    return blocked


def registry_names(entries):
    names = {}
    for addr, entry in entries.items():
        found = re.search(r"(\w+)\s*\(", entry["proto"])
        if found:
            names[addr] = found[1]
    return names


def candidates(cfg, entries, hits, blocked, defined):
    """Use sdk_auto's dependency and initialization checks before narrowing."""
    names = registry_names(entries)
    trial = dict(cfg, sdk=[], sdk_auto=True)
    available = sdk_auto.extend(trial, set(names.values()), defined, log=lambda _: None)
    modules = sdk_auto.auto_modules()
    owners = {}
    for path in trial["sdk"]:
        exports = defined_names([path])
        owners[path.stem] = {pc: n for pc, n in names.items() if n in exports}
    selected, functions = [], {}
    for module in available:
        if module not in modules or not owners[module]:
            continue
        group = [module, *modules[module][2]]
        rows = {pc: n for m in group for pc, n in owners[m].items()}
        if 0 in blocked or any(physical(pc) in blocked or hits.get(pc, {}).get("name") != n
                               for pc, n in rows.items()):
            continue
        selected.extend(m for m in group if m not in selected)
        functions.update(rows)
    return selected, functions


def apply(cfg, registry, native, defined):
    """Check the selected module closure on the current image before codegen."""
    exact = cfg["sdk_auto"]["exact"]
    if cfg["sdk"]:
        raise ValueError("sdk_auto.exact requires an empty explicit sdk list")
    img = matcher().xmatch.Image(cfg["decomp"])
    if sha256(img.data).hexdigest() != exact["sha256"]:
        raise ValueError("SDK selection belongs to another executable")
    blocked = exclusions(cfg, native.functions)
    modules, functions = candidates(cfg, registry.functions, match(img, library()), blocked, defined)
    selected = exact["modules"]
    if selected != modules or functions != exact["functions"]:
        raise ValueError("SDK selection changed or collides with a native function, hook or edit")
    cfg["sdk"] = [sdk_auto.kit_features.KIT / "sdk" / (m + ".c") for m in selected]
    return selected
