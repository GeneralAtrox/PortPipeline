"""Validate direct guest calls before generating the Xenon build tables.

Nearest existing: xb_catalog.reconcile checks catalog coverage after linking.
The translator can emit calls absent from the catalog, including tail calls.
"""
from bisect import bisect_right
import json
import os
from pathlib import Path
import re

# Match the emitter's integer, floating-point and void calls, including compact C.
CALL = re.compile(rb"\btc_callf?\s*\(\s*0[xX]([0-9a-fA-F]{1,8})[uU]?\s*,")
UNIT = re.compile(r"fn_([0-9a-fA-F]{8})\.c")


def direct_calls(gen, cache):
    """Cache per source, never per dispatch table. Removing a target must invalidate closure."""
    old = json.loads(cache.read_bytes()) if cache and cache.is_file() else {}
    current = {}
    with os.scandir(gen) as files:
        for file in files:
            match = UNIT.fullmatch(file.name)
            if not match:
                continue
            pc = match[1]
            stat = file.stat()
            stamp = [stat.st_mtime_ns, stat.st_size]
            row = old.get(pc)
            if not row or row[:2] != stamp:
                src = Path(file.path).read_bytes()
                targets = sorted({int(t, 16) for t in CALL.findall(src)}) if b"tc_call" in src else []
                row = [*stamp, targets]
            current[pc] = row
            yield int(pc, 16), row[2]
    if cache and current != old:
        cache.parent.mkdir(parents=True, exist_ok=True)
        tmp = cache.with_suffix(".tmp")
        tmp.write_text(json.dumps(current, separators=(",", ":")), encoding="utf-8")
        tmp.replace(cache)


def missing_calls(calls, have, imports, replaced, catalog):
    """Return absent target -> one caller, excluding synthetic end-of-body transfers.

    A terminal non-returning call can acquire an extra tc_call to the first
    word past the body (often padding or unwind data). Only exclude such an
    edge when neither a function nor a direct callee/tail is recorded there.
    A mid-entry translation shares its containing function's end.
    """
    starts = sorted(catalog)
    missing = {}
    for caller, targets in calls:
        if caller not in have or not targets or replaced(caller):
            continue
        for target in targets:
            if target in have or target in imports or replaced(target):
                continue
            if target > caller and target not in catalog:
                i = bisect_right(starts, caller)
                if i:
                    start = starts[i - 1]
                    body = catalog[start]
                    addr = f"{target:08x}"
                    if (start + body["size"] == target and addr not in body.get("callees", ())
                            and addr not in body.get("tail_calls", ())):
                        continue
            missing[target] = min(caller, missing.get(target, caller))
    return missing


def validate(gen, have, imports, replaced, wsdir, cache, catalog=None):
    if not catalog:
        # Table-only exports can carry just the import list and staged C.
        path = wsdir / "catalog_inputs.json"
        rows = json.loads(path.read_bytes())["functions"] if path.exists() else []
        catalog = {int(row["addr"], 16): row for row in rows}
    missing = missing_calls(direct_calls(gen, cache), have, imports, replaced, catalog)
    if missing:
        detail = "\n".join(f"  0x{addr:08x} called by 0x{caller:08x}" for addr, caller in sorted(missing.items()))
        raise ValueError(f"{len(missing)} missing direct guest call target(s) before build:\n{detail}")


def validate_archive(build, wsdir, cache):
    """Host-only rebuilds link the published dispatch table, not every cached C file."""
    import xb_catalog
    gen = build / "gen"
    tables = (gen / "tables.c").read_text(encoding="utf-8")
    have, ranges = xb_catalog.dispatch(tables)
    section = tables.split("xb_imp_table[] = {", 1)[1].split("};", 1)[0]
    imports = {int(pc, 16) for pc in re.findall(r"\{0x([0-9a-f]+)u,", section)}
    validate(gen, have, imports, lambda a: any(lo <= a < hi for lo, hi in ranges), wsdir, cache)
