"""Audit an exact retail PDB against the linked Xbox 360 dispatch tables.

Run locally with the mapped PE, corresponding PDB, gen/tables.c, xb_game.h
and a private decomp directory. No PDB contents belong in the repository.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re
import struct

from pdb_parse import Pdb, PUBS

BASE = 0x82000000


def public_functions(pdb):
    stream = pdb.msf.stream(pdb.symrec_si)
    for kind, at in pdb.records(stream, 0, len(stream)):
        if kind not in PUBS:
            continue
        flags, off, seg = struct.unpack_from("<IIH", stream, at + 4)
        if flags & 2:  # CV_PUBSYMFLAGS_FUNCTION, keep folded aliases
            addr = pdb.address(seg, off, BASE)
            if addr is None:
                raise ValueError(f"unmapped public at {seg}:{off:x}")
            yield addr, PUBS[kind](stream, at + 14)[0]


def read_tables(path):
    text = path.read_text(encoding="utf-8")

    def body(name):
        return text.split(name + "[] = {", 1)[1].split("};", 1)[0]

    def addresses(name):
        return {int(x, 16) for x in re.findall(r"\{0x(\w{8})u,", body(name))}

    ranges = [(int(a, 16), int(b, 16)) for a, b in
              re.findall(r"\{0x(\w{8})u, 0x(\w{8})u\}", body("xb_boundary"))]
    return addresses("xb_fn_table"), addresses("xb_imp_table"), ranges


def vtable_slots(pdb, image, executable):
    tables = pdb.vtables(BASE)
    for va, name in sorted(tables.items()):
        for slot in range((len(image) - (va - BASE)) // 4):
            at = va + slot * 4
            if slot and at in tables:
                break
            target, = struct.unpack_from(">I", image, at - BASE)
            if target & 3 or not any(lo <= target < hi for lo, hi in executable):
                break
            yield {"class": name, "table": f"{va:08x}", "slot": slot, "target": f"{target:08x}"}


def audit(image_file, pdb_file, table_file, header, out):
    image = image_file.read_bytes()
    pdb = Pdb(pdb_file)
    info = pdb.msf.stream(1)
    if b"RSDS" + info[12:28] + info[8:12] not in image:
        raise ValueError("PDB GUID and age do not match the mapped retail image")
    pe, = struct.unpack_from("<I", image, 60)
    n, = struct.unpack_from("<H", image, pe + 6)
    opt, = struct.unpack_from("<H", image, pe + 20)
    executable = []
    for i in range(n):
        at = pe + 24 + opt + i * 40
        size, rva = struct.unpack_from("<II", image, at + 8)
        if struct.unpack_from("<I", image, at + 36)[0] & 0x20000000:
            executable.append((BASE + rva, BASE + rva + size))
    if not executable:
        raise ValueError("no executable sections")
    fns, imports, ranges = read_tables(table_file)
    # Count configured mappings separately from unimplemented SDK internals.
    labels = {int(a, 16) for a in re.findall(r"\{0x(\w{8})u,", header.read_text(encoding="utf-8"))}
    labels.update((0x823151f0, 0x82316120))  # Full Auto xb_d3d_entry.h

    def route(addr):
        if any(lo <= addr < hi for lo, hi in ranges):
            return "mapped_sdk" if addr in labels else "sdk_range"
        if addr in fns:
            return "translated"
        if addr in imports:
            return "import"
        return "unlisted"

    public = list(public_functions(pdb))
    aliases = defaultdict(list)
    for addr, name in public:
        aliases[addr].append(name)
    procs = pdb.functions(BASE)
    names = {}
    for addr in sorted(procs.keys() | aliases.keys()):
        row = procs.get(addr, {})
        names[f"{addr:08x}"] = {
            "name": row.get("name") or aliases[addr][0],
            "module": Path(row.get("module", "")).name,
            "library": Path(row.get("lib", "")).name,
            "size": row.get("size"), "route": route(addr), "public": aliases.get(addr, [])}
    slots = list(vtable_slots(pdb, image, executable))
    for s in slots:
        s["route"] = route(int(s["target"], 16))
    summary = {
        "image_sha256": hashlib.sha256(image).hexdigest(),
        "pdb_guid_age_match": True,
        "public_function_records": len(public),
        "public_by_record": Counter(route(a) for a, _ in public),
        "public_unique": len(aliases),
        "public_by_address": Counter(route(a) for a in aliases),
        "procedures_by_address": Counter(route(a) for a, v in procs.items() if not v.get("public_only")),
        "table_entries": len(fns), "vtables": len(pdb.vtables(BASE)), "slots": len(slots),
        "slot_routes": Counter(s["route"] for s in slots),
        "unique_slot_targets": len({s["target"] for s in slots}),
        "unmapped_slots": [s for s in slots if s["route"] in ("sdk_range", "unlisted")],
        "unlisted_public": [f"{a:08x}" for a in aliases if route(a) == "unlisted"]}
    out.mkdir(exist_ok=True, parents=True)
    for name, rows in (("names", names), ("vtables", slots), ("audit", summary)):
        (out / (name + ".json")).write_text(json.dumps(rows, indent=2 if name == "audit" else None), encoding="utf-8")
    # Optional stack symbolization uses a compact, address-sorted local index.
    with (out / "stack.tsv").open("w", encoding="utf-8", newline="\n") as file:
        for addr, row in names.items():
            module = row["module"] or row["library"] or "public"
            file.write(f"{addr}\t{module}\t{row['name']}\n")
    return summary


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("image", "pdb", "tables", "header", "out"):
        parser.add_argument(key, type=Path)
    args = parser.parse_args()
    result = audit(args.image, args.pdb, args.tables, args.header, args.out)
    print(json.dumps(result, indent=2))
    if result["unlisted_public"] or result["slot_routes"].get("unlisted"):
        raise SystemExit("unlisted public or virtual address")
