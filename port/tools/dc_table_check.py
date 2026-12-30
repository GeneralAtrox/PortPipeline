"""Validate constant switch targets before compiling main and overlay translator C.

Generation can reuse already judged C, including translations with no switch at all.
Replay the translator's discovery against the image and the selected functions' bodies.
Nearest existing: sh4translate.jumptab.extent_table, which can extend the local body
after a table but cannot recover missing cases *before* the table.
"""
import json
from pathlib import Path
import re
import sys

# Little-endian jmp @rN and braf rN. Avoid walking the many bodies with no switch.
INDIRECT = re.compile(rb"\x2b[\x40-\x4f]|\x23[\x00-\x0f]")


def word_targets(tr, site, lo, hi):
    """An in-body run of absolute pointers at the proven base of an indexed load.
    Stop at the first code, mutable word or non-pointer. Do not infer a table
    from an isolated word or read through the start of forward case code.
    """
    from sh4translate.jumptab import word_base
    from sh4translate.translate import fold_p0
    base = word_base(tr, site)
    if base is None or not lo <= base < hi:
        return ()
    out = []
    limit = min(base + 4096, hi)
    for addr in range(base, limit, 4):
        if addr + 4 > limit or not tr.img.has(addr, 4) or any(
                tr.local(b) or b in tr.written for b in range(addr, addr + 4)):
            break
        target = fold_p0(tr.img.u32(addr))
        if target & 1 or not lo <= target < hi or not tr.img.has(target, 2):
            break
        if target >= base:
            if target < addr + 4:
                break
            limit = min(limit, target)
        out.append(target)
    return out if len(out) >= 2 else ()


def check(tr):
    """A local case needs a label. A tail call may instead use a real function entry."""
    from sh4translate.gconst import def_table
    from sh4translate.translate import TranslateError
    tr.extent_sites = {}
    tr.discover()
    bounds = tr.ranges + [(a, b + 1) for a, b in tr.body or ()]
    if not bounds:
        return
    lo, hi = min(a for a, _ in bounds), max(b for _, b in bounds)
    for site in sorted(tr.primary):
        if tr.insns[site].op not in ("jmp", "braf"):
            continue
        targets = tr.switches.get(site)
        if targets and targets == tr.extent_sites.get(site):
            targets = word_targets(tr, site, lo, hi) or targets
        elif not targets and tr.dec_used.get(site) is None:
            # def_table normally declines the whole table if one case is absent.
            targets = def_table(tr, site, local_only=False)
            if not targets:
                targets = word_targets(tr, site, lo, hi)
        for target in targets or ():
            if lo <= target < hi and target not in tr.entries and not tr.local(target):
                raise TranslateError(f"{tr.entry:08x}: constant jump table at {site:08x} has unowned interior "
                                     f"target {target:08x}; restore the function body and rejudge")


def verify(paths, selected):
    """Called after SDK and native selection, before writing translator units."""
    if not selected:
        return
    sys.path.insert(0, str(paths.TARGET / "translator"))
    try:
        from sh4translate.jumptab import sleds_of
        from sh4translate.translate import (FunctionTranslator, Image, Signature, TargetFacts,
                                            TranslateError, fold_p0, written_code)
    finally:
        sys.path.pop(0)
    cfg = paths.config()
    facts = TargetFacts.from_target_json(json.loads((paths.TARGET / "target.json").read_text(encoding="utf-8")))
    img = Image(Path(cfg["binary_path"]).read_bytes(), facts.image_base)
    ranges = {}
    for line in paths.FUNCTION_BODIES.read_text(encoding="utf-8").splitlines():
        if len(line.split()) == 3:
            entry, start, end = (int(x, 16) for x in line.split())
            ranges.setdefault(entry, []).append((start, end))
    written, sleds = written_code(cfg), sleds_of(paths.STATE)
    old_ce = getattr(fold_p0, "ce", False)
    fold_p0.ce = bool(cfg.get("ce_user_window"))
    try:
        for addr in selected:
            entry = int(addr, 16)
            meta = paths.read_json(paths.HARNESS / addr / "meta.json")
            body = [(int(a, 16), int(b, 16)) for a, b in meta.get("blocks") or ()]
            blocks = ranges.get(entry, []) + [(a, b + 1) for a, b in body]
            if blocks and not any(INDIRECT.search(img.data, a - img.base, b - img.base) for a, b in blocks):
                continue
            for extent in (body or None, None):  # translate_function retries a short body from the entry
                tr = FunctionTranslator(img, entry, Signature.from_meta(meta), facts, extent,
                                        ranges=ranges.get(entry), written=written)
                tr.entries, tr.sleds = ranges.keys(), sleds.get(entry, {})
                try:
                    check(tr)
                    break
                except TranslateError as exc:
                    if extent is None or not str(exc).startswith("flow reaches"):
                        raise
    except TranslateError as exc:
        raise SystemExit(f"{paths.ROOT}: SH-4 jump-table check for {addr}: {exc}") from exc
    finally:
        fold_p0.ce = old_ce
