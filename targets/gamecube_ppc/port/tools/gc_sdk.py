"""Offline Dolphin SDK and MusyX naming. Does not install handlers or edit the DOL.

Use seed() on a known DOL and reconciled names, or elf_seed() on a symbolized
reference ELF. The CLI matches a saved signature list against a retail catalog.
Unlike gc_names.py, accept only unique, full-length, relocation-masked bodies.
Adapted from the historical SDK matcher at e5829b2b. Preserve internal branch
targets, distinguish ori's source field, and mask paired RAM addresses only.
"""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import re
import struct
import sys

_path = sys.path.copy()
try:
    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
    from gcdisc import dol_sections
    from gc_binary import elf_image
finally:
    sys.path[:] = _path

FAMILIES = ("MTX", "GX", "AX", "OS", "DVD")
SDK = re.compile(r"^_*(?:(?:PS|C_)?(MTX|VEC|QUAT)|(GX|AX|OS|DVD))(?=[A-Z0-9])\w+$")


def family(name):
    m = SDK.fullmatch(name)
    return (m[2] or "MTX") if m else None


def body(dol, sections, pc, size):
    if size < 20 or (pc | size) & 3:
        raise ValueError("expected at least five aligned PPC words")
    for _, offset, address, length in sections["text"]:
        if address <= pc <= address + length - size:
            start = offset + pc - address
            if offset >= 0x100 and start + size <= len(dol):
                return dol[start:start + size]
    raise ValueError(f"outside DOL text at 0x{pc:08x}")


def signature(code):
    if len(code) < 20 or len(code) % 4:
        raise ValueError("short or unaligned PPC body")
    words = list(struct.unpack(f">{len(code)//4}I", code))
    high = {}
    for i, w in enumerate(words):
        op, rd, ra, imm = w >> 26, w >> 21 & 31, w >> 16 & 31, w & 65535
        if op in (16, 18):
            mask = 0x03fffffc if op == 18 else 0xfffc
            sign = (mask + 4) >> 1
            dest = i * 4 + (((w & mask) ^ sign) - sign)
            if w & 3 or not 0 <= dest < len(code):
                words[i] &= ~mask
            high.clear()
            continue
        if op == 15 and not ra and 0x8000 <= imm <= 0x8180:
            high[rd] = i
            continue
        if op in (14, 24) or 32 <= op <= 55:
            source = rd if op == 24 else ra
            if source in high and source != 0:
                words[high[source]] &= 0xffff0000
                words[i] &= 0xffff0000
            elif source in (2, 13) and op != 24:
                words[i] &= 0xffff0000
            if op == 24:
                high.pop(ra, None)
            elif op == 14 or op in (32, 33, 34, 35, 40, 41, 42, 43):
                high.pop(rd, None)
            elif op == 46:
                high.clear()
            if op >= 32 and op % 2 and op != 47:
                high.pop(ra, None)
        elif op not in (59, 63):
            # Unmodelled writes, including indirect transfers, end a pair.
            high.clear()
    return hashlib.sha256(struct.pack(f">{len(words)}I", *words)).hexdigest()


# Dolphin SDK mtx.c, 51 words from stwu r1,-64(r1) through blr.
# Only the lis/addi immediates of Unit01 (words 4 and 7) relocate.
PSMTX_CONCAT = "ea44d1702f1ceee0e1374e792a22682d9125efc0f7415661541d61574cb8fe9b"


def psmtx_concat(ws):
    """Return a unique (entry, Unit01) in DOL text with float GQR0."""
    if ws.facts.fixed.get("gqr0") != 0:
        return None
    match = None
    for pc, ranges in ws.bodies.items():
        if pc & 3 or ranges != [(pc, pc + 204)] or not 0x80000000 <= pc <= 0x81800000 - 204:
            continue
        section = ws.dol.find(pc, 204)
        if not section or not section[2]:
            continue
        base, data, _ = section
        # The generic signature tracker stops at the intervening psq_l.
        code = bytearray(data[pc-base:pc-base+204])
        high = struct.unpack_from(">H", code, 18)[0]
        low = struct.unpack_from(">h", code, 30)[0]
        code[18:20] = code[30:32] = bytes(2)
        if hashlib.sha256(code).hexdigest() != PSMTX_CONCAT:
            continue
        unit = (high << 16) + low
        pair = ws.dol.find(unit, 8)
        if (unit & 3 or not 0x80000000 <= unit <= 0x81800000 - 8 or not pair or pair[2]
                or ws.dol.u32(unit) != 0 or ws.dol.u32(unit + 4) != 0x3f800000 or match):
            return None
        match = pc, unit
    return match


def record(name, code):
    return dict(name=name, family=family(name), size=len(code), sha256=signature(code))


def seed(dol, names):
    """Reconciled rows contain hex address, size in bytes and a single name."""
    sections = dol_sections(dol)
    return [record(r["name"], body(dol, sections, int(r["address"], 16), r["size"]))
            for r in names if family(r["name"]) and r["size"] >= 20]


def elf_seed(path):
    image, base, symbols, executable = elf_image(path)
    return [record(name, image[a-base:a-base+n]) for name, a, n, kind, *_ in symbols
            if kind == 2 and family(name) and n >= 20 and not n % 4
            and any(lo <= a <= hi - n for lo, hi in executable)]


def match(dol, catalog, references, protected=()):
    """Only emit one-to-one names. Ambiguity checks include protected rows."""
    sections = dol_sections(dol)
    names, targets = defaultdict(set), defaultdict(set)
    for row in references:
        if not family(row["name"]) or row["family"] != family(row["name"]):
            raise ValueError("invalid SDK name or family")
        names[row["size"], row["sha256"]].add(row["name"])
    sizes = {k[0] for k in names}
    for row in catalog["functions"]:
        size, pc = row["bytes"], int(row["addr"], 16)
        if size in sizes:
            key = size, signature(body(dol, sections, pc, size))
            if key in names:
                targets[key].add(pc)
    candidates = []
    ambiguous = []
    for (size, digest), pcs in targets.items():
        choices = names[size, digest]
        if len(choices) != 1 or len(pcs) != 1:
            ambiguous.append(dict(names=sorted(choices), addresses=sorted(pcs)))
            continue
        name, pc = next(iter(choices)), next(iter(pcs))
        candidates.append(dict(address=f"{pc:08x}", name=name, family=family(name), size=size, sha256=digest))
    counts = Counter(r["name"] for r in candidates)
    addresses = Counter(r["address"] for r in candidates)
    matched, collisions = [], []
    for row in sorted(candidates, key=lambda r: r["address"]):
        if counts[row["name"]] > 1 or addresses[row["address"]] > 1:
            ambiguous.append(row)
        elif int(row["address"], 16) in protected:
            collisions.append(row)
        else:
            matched.append(row)
    totals = Counter(r["family"] for r in matched)
    return dict(dol_sha256=hashlib.sha256(dol).hexdigest(), families={k: totals[k] for k in FAMILIES},
                matched=matched, ambiguous=ambiguous, collisions=collisions)


def read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--dol", type=Path, required=True)
    cli.add_argument("--catalog", type=Path, required=True)
    refs = cli.add_mutually_exclusive_group(required=True)
    refs.add_argument("--references", type=Path, help="saved signature list")
    refs.add_argument("--elf", type=Path, help="symbolized reference ELF")
    refs.add_argument("--names", type=Path, help="reconciled names for --reference-dol")
    cli.add_argument("--reference-dol", type=Path)
    cli.add_argument("--protected", type=Path, required=True, help="JSON list of reserved hex PCs")
    cli.add_argument("--out", type=Path, required=True)
    args = cli.parse_args()
    if bool(args.names) != bool(args.reference_dol):
        cli.error("--names and --reference-dol must be supplied together")
    if args.names:
        references = seed(args.reference_dol.read_bytes(), read(args.names))
    else:
        references = elf_seed(args.elf) if args.elf else read(args.references)
    result = match(args.dol.read_bytes(), read(args.catalog), references,
                   {int(a, 16) for a in read(args.protected)})
    args.out.write_text(json.dumps(result, sort_keys=True) + "\n", encoding="utf-8")
    print(result["families"])
    if result["collisions"]:
        raise SystemExit("SDK collision with protected PCs")
