"""Dreamcast build-time guest registrations for --version and native C exclusion.

Nearest existing: tools/merge_rules/hooks.py checks new registrations across a
tree. Here only the sources of this build and its configured tables count.
"""
from collections import defaultdict
import importlib.util
import json
from pathlib import Path
import re


def scanner():
    path = Path(__file__).resolve().parents[2] / "tools/merge_rules/hooks.py"
    spec = importlib.util.spec_from_file_location("dc_hook_scan", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def binding_table(text, signature):
    """Expand a local array[i].addr installer once per row, including
    separate owners registering different callbacks for the same PC."""
    member = re.search(r"\b(\w+)\[[^\]]+\]\.(?:addr|pc)\b", signature)
    if not member:
        return []
    table = re.search(rf"\b{member[1]}\s*\[\s*\d*\s*\]\s*=\s*\{{([^;]*)\}}\s*;", text)
    if not table or "(DcAround)" in table[1]:
        return []
    return re.findall(r"\{\s*0[xX]([0-9A-Fa-f]{8})[uU]?\s*,", table[1])


def registrations(cfg):
    """Guest hooks and patches only. The SDK matcher excludes all hardware separately."""
    return build_registrations(cfg)[:2]


def build_registrations(cfg):
    """(hooks, patches, hardware, observers). An observer is a port_hook_call site, which counts as a hook too."""
    game = Path(cfg["dir"])
    sites = game / "addons/hook_sites.json"
    hooks = list(cfg.get("wrap", {})) + list((cfg.get("wide_cull") or {}).get("functions", []))
    patches = [pc for pc, edits in (cfg.get("tx_edits") or {}).get("edits", {}).items() for _ in edits]
    for table in cfg.get("move_tables") or ():
        patches += [entry.split("@")[0] for entry in table["ends"] + table["counts"]]
        patches.append(None)  # the relocation itself
    sources = set(map(Path, cfg.get("sources", [])))
    typed = set()
    if sites.is_file():
        typed.update(json.loads(sites.read_text(encoding="utf-8")))
        sources.update(sites.parent.rglob("*.c"))
    for folder in [game, game / "src"]:
        sources.update(folder.glob("*.h"))
    online = game / "online.cmake"
    if online.is_file():
        # Legacy per-title CMake files append game units outside game.json.
        sources.update((game / "src").glob("*.c"))
        hooks += re.findall(r"\bfn_([0-9a-fA-F]{8})\s*=", online.read_text(encoding="utf-8"))
    hardware, observers = [], []
    if cfg.get("hardware"):
        # Count HLE bindings supplied by the game separately from the kit's SDK.
        # A runtime installer at the same PC still counts below.
        from gen_port_names import defined_names
        names = defined_names(p for p in sources if p.suffix == ".c")
        hardware = [pc for pc, name in cfg["hardware"].items() if name in names]
    scan = scanner()
    constants = defaultdict(set)
    code = [scan.clean_code(p.read_text(encoding="utf-8", errors="replace")) for p in sorted(sources)]
    for text in code:
        for name, value in scan.DEFINE.findall(text):
            constants[name].add(scan.literal(value))
        for name, value in scan.CONSTANT.findall(text):
            constants[name].update(scan.literal(n) for n in scan.NUMBER.findall(value))
    # A single installer can bind multiple owners at the same site.
    bindings = [pc.lower() for text in code for pc in
                re.findall(r"\{\s*0[xX]([0-9A-Fa-f]{8})[uU]?\s*,\s*\(DcAround\)", text)]
    for text in code:
        for signature, pcs in scan.registrations(text, constants):
            name = signature.split("(")[0]
            if name in ("port_hook_call", "dc_hook_add"):
                rows = binding_table(text, signature)
                if rows:
                    hooks.extend(row.lower() for row in rows)
                    if name == "port_hook_call":
                        observers.extend(row.lower() for row in rows)
                    continue
                if typed and not pcs and "].addr" in signature:
                    continue  # cross-unit installer, covered by DcAround rows and hook_sites
                dest = hooks
            elif pcs and any(word in name.lower() for word in ("patch", "code", "insn")):
                dest = patches
            else:
                continue
            found = [f"{pc:08x}" for pc in pcs] or [None]
            dest.extend(found)
            if name == "port_hook_call":
                observers.extend(found)
    return hooks + bindings + sorted(typed.difference(bindings, hooks)), patches, hardware, observers
