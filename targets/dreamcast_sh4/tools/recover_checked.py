"""Import fresh SH-4 port-form comparisons into a staged selection.

Nearest existing: recover_dispatch.py handles archived boot pools with a second
verdict ledger. Here the evidence is the dp_judge mirror, including fresh test
vectors, and an actual comparison. Use this after preparing undeclared entries,
or rechecking stale or unproven selections. Generator and route checks still
apply. A new shard preserves the old evidence. No existing C is overwritten.

First use GAME GEN --prepare-list FILE for the bare logging addresses. Add
--runtime PORT_LOG to narrow to observed calls or --leaf-bytes N to limit
the batch to short leaves. Prepare @FILE in a matching scratch project and
judge with dp_judge --all --sp-input. Then pass GAME GEN POOL --report FILE
to review the screen before a staged --apply. Regenerate and replay the
result. Use --declared only after checking the named SDK functions.
"""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re

import recover_dispatch as rd


def comparison(row, path, harness):
    if (row.get("verdict") != "PASS" or row.get("stage") != "compare" or row.get("failing") != 0
            or not row.get("total") or row.get("run_error") or row.get("diff")
            or (row.get("junk_ram") or {}).get("failing")):
        return "no full comparison"
    if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != row.get("sha256"):
        return "C hash mismatch"
    if any(not (harness / name).is_file() or (harness / name).stat().st_size == 0
           for name in ("meta.json", "vectors.txt", "expected.txt", "oracle_summary.json")):
        return "incomplete oracle"
    summary = rd.read(harness / "oracle_summary.json")
    dev, hidden = summary.get("dev_valid", 0), summary.get("hidden_valid", 0)
    if not dev or not hidden or dev + hidden != row["total"]:
        return "incomplete vector comparison"
    return None


def selection(game, gen, overlay):
    cfg = rd.read(game / "game.json")
    ws = (game / cfg["decomp"]).resolve()
    digest = rd.workspace_digest(ws)
    if digest not in cfg["boot_sha256"] or digest not in (gen / "include/port_config.h").read_text():
        raise SystemExit("Mismatch between generated port and boot image")
    if overlay:
        import gen_overlays
        units = [u for u in gen_overlays.load_units(game) if u["prefix"] == overlay]
        if not units or any(u["slot"] or not u["tx"] or u["tx"] != units[0]["tx"] for u in units):
            raise SystemExit("Expected one fixed-address overlay selection")
        ws, dest = units[0]["ws"], units[0]["tx"]
        folder = gen / "overlays" / overlay
        stubs = dict(rd.STUB.findall((folder / "stubs.c").read_text()))
        ready = set(re.findall(r"static void g_([0-9a-f]{8})\(", (folder / "txglue.c").read_text()))
        protected = {a for u in units for k in ("wrap", "native") for a in u[k]}
        ranges = [r for u in units for r in u["ranges"]]
        entries = {f["addr"]: f["bytes"] for f in rd.read(ws / "state/catalog.json")["functions"]
                   if f["addr"] in stubs and any(lo <= int(f["addr"], 16) < hi for lo, hi in ranges)}
        return ws, dest, entries, stubs, ready - stubs.keys(), protected
    dest = (game / cfg["translator_c"]["dir"]).resolve()
    entries, stubs = rd.dispatch(gen)
    protected = set(cfg.get("hardware", {})) | set(cfg.get("wrap", {})) | set(cfg.get("not_code", {}))
    return ws, dest, entries, stubs, entries.keys() - stubs.keys(), protected


def plan(game, gen, overlay, declared, defer, runtime, limit):
    """Select actual logging bodies, never unimplemented-looking dispatch names alone."""
    ws, _, entries, stubs, _, protected = selection(game, gen, overlay)
    todo = (entries.keys() & stubs.keys()) - protected - defer
    if not declared:
        if overlay:
            todo = {a for a in todo if stubs[a] == "fn_" + a and not (ws / "harness" / a / "meta.json").exists()}
        else:
            todo &= {a for f in gen.glob("dispatch_*.c") for a, _ in rd.STUB.findall(f.read_text(encoding="utf-8"))}
    if runtime:
        todo &= set(re.findall(r"^STUB #\d+ ([0-9a-f]{8})\b", runtime.read_text(errors="replace"), re.M))
    if limit:
        todo &= {f["addr"] for f in rd.read(ws / "state/catalog.json")["functions"]
                 if f["bytes"] <= limit and not any(f.get(k) for k in
                 ("callees", "loops", "indirect_calls", "hw_refs", "sys_ops", "sq_refs", "sr_ops"))}
    return sorted(todo)


def checked_meta(ws, mirror, a):
    meta = rd.recovered_meta(ws, mirror, a)
    if meta:
        return meta
    # A fresh comparison can supersede an earlier vector-generation timeout.
    # Keep the old metadata on disk and require every structural field to agree.
    old = ws / "harness" / a / "meta.json"
    fresh = mirror / "harness" / a / "meta.json"
    if not old.is_file() or not fresh.is_file():
        return None
    before, after = rd.read(old), rd.read(fresh)
    why = before.get("unsupported") or ""
    if not isinstance(why, str) or not why.startswith("oracle: vector generation did not finish in time"):
        return None
    keys = (before.keys() | after.keys()) - {"unsupported", "oracle_stamp"}
    if not after.get("unsupported") and all(before.get(k) == after.get(k) for k in keys):
        return after
    return None


def assess(game, gen, pool, *, declared=False, defer=frozenset(), overlay=None):
    ws, dest, entries, stubs, ready, protected = selection(game, gen, overlay)
    digest = rd.workspace_digest(ws)
    if dest == pool.resolve():
        raise SystemExit("Expected a separate staged selection")
    rows, old = rd.tx_port.judge_rows(pool), rd.tx_port.judge_rows(dest)
    projects = {path.parent.name for _, path in rows.values()}
    if len(projects) != 1 or not old:
        raise SystemExit("Expected one dp_judge mirror and a populated selection")
    mirror = pool / "mirror" / projects.pop()
    if rd.workspace_digest(mirror) != digest:
        raise SystemExit("Wrong judge image")
    _, paths, readable = rd.gen_port.load_core(ws, rd.ROOT)
    from core import readable_abi
    reg = readable.Registry()
    catalog = {f["addr"]: f for f in rd.read(ws / "state/catalog.json")["functions"]}
    bodies, origin = rd.intervals(ws), rd.intervals(mirror)
    rd.tx_keep.tx_setup(rd.ROOT, dict(discover=False, simplify="all", nocomments=False, sp_input=True, compact=False))
    candidates, reasons = {}, {}
    for a, (row, path) in sorted(rows.items()):
        h = mirror / "harness" / a
        reason = comparison(row, path, h)
        if reason:
            reasons[a] = reason
            continue
        if a in defer or a in protected or a not in entries:
            reasons[a] = "deferred or intercepted"
            continue
        if a not in stubs:
            prev, file = old.get(a, ({}, None))
            if (prev.get("verdict") not in ("PASS at cap", "NOVECTORS", "NEEDS_INPUTS")
                    or not file or not file.is_file() or file.read_bytes() != path.read_bytes()
                    or not (gen / "tx" / f"tx_{a}.c").is_file()):
                reasons[a] = "already implemented or different C"
                continue
        elif not declared and (a in reg.functions or stubs[a] != "fn_" + a):
            reasons[a] = "declared"
            continue
        info = catalog.get(a, {})
        meta = checked_meta(ws, mirror, a)
        if (not rd.compatible(meta, a, entries[a], bodies.get(a))
                or info.get("bytes") != entries[a] or bodies[a] != origin.get(a)):
            reasons[a] = "body or metadata mismatch"
            continue
        # Re-proving unchanged C cannot introduce another guest call or side effect.
        if a in stubs and any(info.get(k) for k in ("hw_refs", "sys_ops", "sq_refs", "sr_ops")):
            reasons[a] = "hardware or system state"
            continue
        deps, error = rd.validate_body(paths, mirror, reg, readable_abi, a, meta, path,
                                       trial=True, unchanged=a not in stubs)
        if error:
            reasons[a] = error
        else:
            candidates[a] = deps
    rd.closed(candidates, ready, reasons)
    return ws, mirror, dest, {a: rows[a] for a in candidates}, reasons


def publish(ws, mirror, dest, rows):
    if not rows:
        return
    label = "checked" + hashlib.sha256("".join(a + r["sha256"] for a, (r, _) in sorted(rows.items())).encode()).hexdigest()[:16]
    shard = dest / ("results_translated_sp_" + label + ".json")
    target = dest / "translated_sp" / label
    if shard.exists():
        raise SystemExit("Recovery shard already exists")
    files = []
    for a, (row, path) in rows.items():
        content = path.read_bytes()
        meta = checked_meta(ws, mirror, a)
        if (not meta or comparison(row, path, mirror / "harness" / a)
                or hashlib.sha256(content).hexdigest() != row["sha256"]):
            raise SystemExit(f"Changed judge evidence for {a}")
        files.append((a, content, meta))
    if target.exists():
        raise SystemExit("Recovery C directory already exists")
    target.mkdir(parents=True)
    for a, content, meta in files:
        out = ws / "harness" / a / "meta.json"
        if not out.exists():
            out.parent.mkdir(parents=True, exist_ok=True)
            with out.open("x", encoding="utf-8") as f:
                json.dump(meta, f)
        with (target / (a + ".c")).open("xb") as f:
            f.write(content)
    with shard.open("x", encoding="utf-8") as f:
        json.dump([row for row, _ in rows.values()], f)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("game", "gen"):
        parser.add_argument(key, type=Path)
    parser.add_argument("pool", type=Path, nargs="?")
    parser.add_argument("--prepare-list", type=Path, help="write input to prepare_list.py")
    parser.add_argument("--runtime", type=Path, help="only plan stub hits from this port log")
    parser.add_argument("--leaf-bytes", type=int, help="only plan short leaves up to this size")
    parser.add_argument("--overlay", help="generated prefix of a fixed-address overlay")
    parser.add_argument("--declared", action="store_true", help="also check declared logging functions")
    parser.add_argument("--defer", type=Path, help="space-separated addresses to exclude from the trial")
    parser.add_argument("--report", type=Path)
    parser.add_argument("--apply", action="store_true")
    args = parser.parse_args()
    defer = set(args.defer.read_text().split()) if args.defer else set()
    if args.prepare_list:
        if args.pool or args.apply or args.report or (args.leaf_bytes is not None and args.leaf_bytes < 1):
            parser.error("planning needs GAME GEN and optionally a positive size, without POOL, --apply or --report")
        addrs = plan(args.game, args.gen, args.overlay, args.declared, defer, args.runtime, args.leaf_bytes)
        args.prepare_list.write_text(" ".join(addrs) + "\n", encoding="ascii")
        print(len(addrs), "logging functions")
        return
    if args.runtime or args.leaf_bytes is not None or not args.pool:
        parser.error("supply POOL for recovery, or --prepare-list to plan")
    ws, mirror, dest, rows, reasons = assess(args.game, args.gen, args.pool, declared=args.declared,
                                            defer=defer, overlay=args.overlay)
    if args.report:
        args.report.write_text(json.dumps({"candidates": sorted(rows), "excluded": reasons}) + "\n")
    print(len(rows), "candidates", Counter(x.split()[0] for x in reasons.values()))
    if args.apply:
        publish(ws, mirror, dest, rows)


if __name__ == "__main__":
    main()
