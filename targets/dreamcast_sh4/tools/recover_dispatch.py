"""Recover omitted SH-4 PASS rows in a staged translator selection.

Nearest existing: onboard_dc_rejudge.coverage_rows reconstructs a whole pool. It
doesn't intersect an existing dispatch with it or check the newly reachable calls.
Use --source for an independent workspace with matching binary and missing
harness metadata. Use --trial only in an isolated replay stage. It permits
loaded call arguments, so rerun each affected route before installing.
Run after gen_port --engine. Supply a port directory, its *_gen directory and
the full translator pool. Dry run by default. --apply adds one results shard
and missing C files to the staged translator_c.dir. Regenerate and replay after
applying. No changes to judge evidence, registry, guest image or dispatch code.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re
import sys

TARGET = Path(__file__).resolve().parents[1]
ROOT = TARGET.parents[1]
sys.path[:0] = [str(ROOT / "port/tools"), str(TARGET / "translator"), str(TARGET / "translator/tools")]
import gen_port
import tx_keep
import tx_port

STUB = re.compile(r'port_stub\(0x([0-9a-f]{8})u, "([^"]+)"')
ENTRY = re.compile(r'\{0x([0-9a-f]{8})u, \(PortFn\)\w+, "[^"]+", (\d+)u\}')
CALL = re.compile(r'\btc_callf?\(([^,]+),')
# The catalog can miss a PC-relative register base when the actual access
# adds a dynamic offset or a different function consumes the pointer.
ASIC = re.compile(r"\b0x(?:00|80|a0)5f[0-9a-f]{4}u\b")
LOAD_ARG = re.compile(r'\br[4-7]\s*=\s*rd32\(')


def read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def dispatch(gen):
    """Use the actual build, including callable addresses outside game ranges."""
    entries, stubs = {}, {}
    for f in gen.glob("dispatch_*.c"):
        text = f.read_text(encoding="utf-8")
        entries.update((a, int(size)) for a, size in ENTRY.findall(text))
        stubs.update(STUB.findall(text))
    for f in gen.glob("stubs_*.c"):
        stubs.update(STUB.findall(f.read_text(encoding="utf-8")))
    if not entries or not stubs.keys() <= entries.keys():
        raise SystemExit("Missing or inconsistent generated dispatch")
    return entries, stubs


def spans(blocks):
    """Harness blocks are inclusive. Coalesce adjacent basic blocks only."""
    result = []
    for lo, hi in sorted((int(x, 16), int(y, 16) + 1) for x, y in blocks):
        if result and result[-1][1] == lo:
            result[-1] = result[-1][0], hi
        else:
            result.append((lo, hi))
    return result


def closed(candidates, ready, reasons):
    """Keep recursive groups together. Reject dependencies on any missing body."""
    while True:
        available = ready | candidates.keys()
        blocked = {a: sorted(deps - available) for a, deps in candidates.items() if deps - available}
        if not blocked:
            return
        for a, missing in blocked.items():
            del candidates[a]
            reasons[a] = "unresolved callee " + missing[0]


def workspace_digest(ws):
    project = read(ws / "project.json")
    digest = hashlib.sha256((ws / project["binary"]).read_bytes()).hexdigest()
    if project["target"] != TARGET.name or digest != project["binary_sha256"]:
        raise SystemExit("Mismatched SH-4 project or binary")
    return digest


def intervals(ws):
    result = defaultdict(list)
    for line in (ws / "state/function_bodies.txt").read_text().splitlines():
        if line.strip():
            a, lo, end = line.split()
            result[a].append((int(lo, 16), int(end, 16)))
    return {a: sorted(parts) for a, parts in result.items()}


def compatible(meta, a, size, blocks):
    return (meta and not meta.get("unsupported") and meta.get("addr") == a
            and blocks and meta.get("bytes") == size == sum(hi - lo for lo, hi in blocks)
            and spans(meta.get("blocks", [])) == blocks)


def latest_checks(ws):
    """Coverage-only mirrors retain the most recent oracle status in this ledger."""
    ledger = ws / "state/wave_game_translate.tsv"
    result = {}
    if ledger.exists():
        for line in ledger.read_text(encoding="utf-8", errors="replace").splitlines():
            fields = line.split("\t")
            if len(fields) >= 4:
                result[fields[0]] = fields[1:4]
    return result


def recovered_meta(ws, source, a):
    file = ws / "harness" / a / "meta.json"
    donor = source / "harness" / a / "meta.json"
    if not donor.is_file():
        return None
    meta = read(donor)
    if file.is_file():
        local = read(file)
        keys = ("addr", "bytes", "signature", "ret", "params", "blocks", "unsupported")
        if any(local.get(k) != meta.get(k) for k in keys):
            return None
        return local
    return meta


def validate_body(paths, source, reg, readable_abi, a, meta, path, *, trial=False, unchanged=False):
    """Validate against the destination. Unchanged C adds no new call edges."""
    # Translate in the destination image and catalog, consulting only the
    # donor's meta when the staged port has never declared this function.
    harness = paths.HARNESS
    try:
        if not (harness / a / "meta.json").is_file():
            paths.HARNESS = source / "harness"
        _, text, failure = tx_keep.tx_one(a)
    finally:
        paths.HARNESS = harness
    if failure or path.read_text(encoding="utf-8") != text:
        return None, "current translation differs"
    try:
        tx_port.inbound_c(reg, readable_abi, a, reg.proto(a, meta), meta, path, text)
    except tx_port.GlueError as error:
        return None, "ABI " + str(error)
    if unchanged:
        return set(), None
    code = tx_port.COMMENT.sub("", text)
    if ASIC.search(code):
        return None, "hardware register base"
    targets = CALL.findall(code)
    if any(not re.fullmatch(r"0x[0-9a-f]{8}u", t) for t in targets):
        return None, "indirect call"
    # A harness supplies a valid object graph even when an initializer
    # is absent at runtime. Defer potential pointer forwarding to a
    # live check. This conservative screen also catches scalar loads.
    if not trial and targets and LOAD_ARG.search(code, 0, code.rfind("tc_call")):
        return None, "loaded argument before call"
    return {t[2:-1] for t in targets}, None


def recover(game, gen, pool, *, source=None, trial=False, defer=frozenset()):
    cfg = read(game / "game.json")
    ws = (game / cfg["decomp"]).resolve()
    digest = workspace_digest(ws)
    source = source.resolve() if source else ws
    if (digest not in cfg["boot_sha256"] or digest not in (gen / "include/port_config.h").read_text()
            or (source != ws and workspace_digest(source) != digest)):
        raise SystemExit("Workspace, configuration and generated dispatch must share the boot SHA-256")
    dest = (game / cfg["translator_c"]["dir"]).resolve()
    if dest == pool.resolve() or not any(dest.glob("results_translated_sp_*.json")):
        raise SystemExit("Expected separate, populated translator selection and source pool")
    _, paths, readable = gen_port.load_core(ws, ROOT)
    from core import readable_abi
    reg = readable.Registry()
    entries, stubs = dispatch(gen)
    catalog = {f["addr"]: f for f in read(ws / "state/catalog.json")["functions"]}
    origin = {f["addr"]: f for f in read(source / "state/catalog.json")["functions"]}
    verdicts = read(source / "state/translator_verdicts.json")["functions"]
    ledger = latest_checks(source)
    bodies, other = intervals(ws), intervals(source)
    selected, rows = tx_port.judge_rows(dest), tx_port.judge_rows(pool)
    tx_keep.tx_setup(ROOT, dict(discover=False, simplify="all", nocomments=False, sp_input=True, compact=False))
    candidates, reasons = {}, {}
    protected = set(cfg.get("hardware", {})) | set(cfg.get("wrap", {})) | set(cfg.get("not_code", {}))
    for a, name in sorted(stubs.items()):
        if a in defer:
            reasons[a] = "deferred by replay"
            continue
        if name != "fn_" + a or a in protected or a in reg.functions:
            reasons[a] = "declared or intercepted"
            continue
        if a in selected:
            reasons[a] = "selection already has a row"
            continue
        if verdicts.get(a) != "PASS" or a not in rows or rows[a][0].get("verdict") != "PASS":
            reasons[a] = "no ordinary PASS in both sources"
            continue
        info = catalog.get(a)
        evidence = origin.get(a)
        if not info or not evidence or any(r.get(k) for r in (info, evidence)
                                           for k in ("hw_refs", "sys_ops", "sq_refs", "sr_ops")):
            reasons[a] = "hardware or system state"
            continue
        meta = recovered_meta(ws, source, a)
        if (not compatible(meta, a, entries[a], bodies.get(a)) or bodies[a] != other.get(a)
                or info["bytes"] != entries[a] or evidence["bytes"] != entries[a]):
            reasons[a] = "body or metadata mismatch"
            continue
        row, path = rows[a]
        if row.get("stage") == "coverage_tsv" and ledger.get(a) != ["PASS", "compare", "current"]:
            reasons[a] = "missing or stale comparison"
            continue
        sha = row.get("sha256")
        if not path.is_file() or hashlib.sha256(path.read_bytes()).hexdigest() != sha:
            reasons[a] = "C hash mismatch"
            continue
        deps, error = validate_body(paths, source, reg, readable_abi, a, meta, path, trial=trial)
        if error:
            reasons[a] = error
        else:
            candidates[a] = deps
    closed(candidates, entries.keys() - stubs.keys(), reasons)
    return dest, {a: rows[a] for a in candidates}, reasons


def apply(dest, rows, *, ws=None, source=None):
    """Publish only after all hashes pass. Existing verdicts always win."""
    if not rows:
        return
    names = {path.parent.name for _, path in rows.values()}
    if len(names) != 1:
        raise SystemExit("Mixed translator projects")
    name = names.pop()
    # Multiple independent recovery batches may share the same source name.
    if (dest / f"results_translated_sp_{name}.json").exists():
        name += "_recovery" + hashlib.sha256("".join(sorted(rows)).encode()).hexdigest()[:12]
    target = dest / "translated_sp" / name
    target.mkdir(parents=True, exist_ok=True)
    data = json.dumps([row for row, _ in rows.values()]) + "\n"
    shard = dest / f"results_translated_sp_{name}.json"
    if shard.exists() or rows.keys() & tx_port.judge_rows(dest).keys():
        raise SystemExit("Selection changed")
    for row, src in rows.values():
        dst = target / src.name
        content = src.read_bytes()
        if hashlib.sha256(content).hexdigest() != row["sha256"]:
            raise SystemExit(f"Changed input {src}")
        if dst.exists():
            if dst.read_bytes() != content:
                raise SystemExit(f"Conflicting file {dst}")
        else:
            with dst.open("xb") as f:
                f.write(content)
    if source and ws and source.resolve() != ws.resolve():
        for a in rows:
            meta = recovered_meta(ws, source, a)
            if not meta:
                raise SystemExit(f"Missing or conflicting metadata for {a}")
            out = ws / "harness" / a / "meta.json"
            if not out.is_file():
                out.parent.mkdir(exist_ok=True, parents=True)
                with out.open("x", encoding="utf-8") as f:
                    json.dump(meta, f)
    with shard.open("x", encoding="utf-8") as f:
        f.write(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("game", "gen", "pool"):
        parser.add_argument(key, type=Path)
    parser.add_argument("--report", type=Path)
    parser.add_argument("--source", type=Path, help="workspace that produced the pool")
    parser.add_argument("--trial", action="store_true", help="allow loaded arguments in a scratch stage")
    parser.add_argument("--defer", type=Path, help="space-separated addresses rejected during replay")
    parser.add_argument("--apply", action="store_true")
    args = parser.parse_args()
    defer = set(args.defer.read_text().split()) if args.defer else set()
    dest, rows, reasons = recover(args.game, args.gen, args.pool, source=args.source, trial=args.trial, defer=defer)
    if args.report:
        args.report.write_text(json.dumps({"candidates": sorted(rows), "excluded": reasons}) + "\n")
    print(len(rows), "candidates", Counter(s.split(" ")[0] for s in reasons.values()))
    if args.apply:
        ws = (args.game / read(args.game / "game.json")["decomp"]).resolve()
        apply(dest, rows, ws=ws, source=args.source)


if __name__ == "__main__":
    main()
