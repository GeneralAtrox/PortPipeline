"""Read GBA cartridges and GameCube disc filesystems, DOL sections and code candidates.

Nearest existing: tools/AutoOnboard/onboard_gc.py - prepares a single port, without pairwise file or code analysis.
"""
import hashlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

from region_diff_model import Media, digest, mapped, nintendo, part, save_candidates, string


def census(media):
    # Use the same entry discovery and RAM copy mapping as the native translator.
    folder = Path(__file__).resolve().parents[1] / "targets/gba_arm7/translator"
    sys.path.insert(0, str(folder))
    try:
        from gba_census import Census, header
    finally:
        sys.path.pop(0)
    rom = media.main
    start = header(rom)["entry"]
    if start is None:
        raise ValueError("No GBA reset branch for census")
    reader = Census(rom)
    funcs, tables, outside = reader.discover([(start, False)])
    covered = bytearray(len(rom))
    count = spans = length = 0
    for key, insns in funcs.items():
        h = hashlib.sha256()
        end = None
        for ins in sorted(insns, key=lambda i: i.addr):
            off = reader.offset(ins.addr, ins.size)
            if off is None:
                raise ValueError("Unmapped instruction in census")
            covered[off:off + ins.size] = b"\1" * ins.size
            spans += ins.addr != end
            end = ins.addr + ins.size
            length += ins.size
            count += 1
            h.update(struct.pack("<I", ins.addr))
            h.update(rom[off:off + ins.size])
        media.functions[key] = h.digest()
    thumb = sum(k[1] for k in funcs)
    media.executable["census"] = {"Functions": len(funcs), "Thumb / ARM": f"{thumb:,} / {len(funcs)-thumb:,}",
                                 "Instructions": count, "Jump tables": len(tables), "Unmapped targets": len(outside),
                                 "Instruction ranges": spans, "Range bytes": length,
                                 "Distinct ROM bytes": covered.count(1)}


def gba(path, use_census=False):
    rom = path.read_bytes()
    part(rom, 0, 192)
    code = string(rom[172:176])
    valid = (sum(rom[160:189]) + 25 + rom[189]) % 256 == 0
    tags = sorted(set(m.decode() for m in re.findall(
        rb"(?:SRAM(?:_F)?|FLASH(?:512|1M)?|EEPROM)_V[0-9]{3}", rom)))
    fields = {"Internal title": string(rom[160:172]), "Game code": code, "Maker code": string(rom[176:178]),
              "ROM version": rom[188], "Header checksum": f"0x{rom[189]:02X} ({'valid' if valid else 'invalid'})",
              "Save library": ", ".join(tags) or "No tag found"}
    media = Media("GBA", nintendo(code), "ROM", fields, len(rom), digest(rom), filesystem=False)
    media.boot("ROM", rom)
    media.save = {"Game code": code, "Native save filename": f"gba-{int.from_bytes(rom[172:176], 'little'):08x}.sav"}
    if use_census:
        census(media)
    return media


def fst(media, buf, table):
    count = struct.unpack_from(">I", table, 8)[0]
    if not count or not table[0] or count * 12 > len(table):
        raise ValueError("Invalid FST root")
    folders = [(count, "")]
    for i in range(1, count):
        while i >= folders[-1][0]:
            folders.pop()
        ref, off, size = struct.unpack_from(">III", table, i * 12)
        start = count * 12 + (ref & 0xffffff)
        end = table.find(b"\0", start)
        if end <= start:
            raise ValueError("Invalid FST string offset")
        name = folders[-1][1] + string(table[start:end])
        if ref >> 24:
            if not i < size <= folders[-1][0]:
                raise ValueError("Invalid FST directory range")
            folders.append((size, name + "/"))
        else:
            media.extent(name, buf, off, size)


def call_spans(media):
    """Partition each text section at direct relative branch-and-link targets."""
    chunks = []
    targets = set()
    for sec in media.executable["sections"].values():
        if sec["kind"] != "text":
            continue
        base = sec["address"]
        data = part(media.main, sec["offset"], sec["size"])
        chunks.append((base, data))
        for i, (word,) in enumerate(struct.iter_unpack(">I", data[:len(data)//4*4])):
            if word & 0xfc000003 == 0x48000001:
                displacement = ((word & 0x03fffffc) ^ 0x2000000) - 0x2000000
                targets.add(base + i * 4 + displacement)
    for base, data in chunks:
        cuts = sorted(t - base for t in targets if base <= t < base + len(data)) + [len(data)]
        for start, end in zip(cuts, cuts[1:]):
            media.functions[base + start] = digest(data[start:end])


def gamecube(stack, path, buf):
    fmt = path.suffix[1:].upper()
    if fmt == "RVZ":
        tool = shutil.which("dolphin-tool")
        if not tool:
            raise ValueError("RVZ conversion requires dolphin-tool on PATH")
        tmp = Path(stack.enter_context(tempfile.TemporaryDirectory())) / "disc.iso"
        subprocess.run([tool, "convert", "-i", str(path), "-o", str(tmp), "-f", "iso"], check=True)
        buf = mapped(stack, tmp)
        fmt = "RVZ (decoded ISO)"
    if buf[28:32] != b"\xc2\x33\x9f\x3d":
        raise ValueError("Missing GameCube disc magic")
    game_id = string(buf[:6])
    dol, off, size = struct.unpack_from(">III", buf, 0x420)
    table = part(buf, off, size)
    fields = {"Internal title": string(buf[32:0x400]), "Game ID": game_id, "Maker code": string(buf[4:6]),
              "Disc number": buf[6], "Revision": buf[7], "FST offset": f"0x{off:X}", "FST bytes": size}
    media = Media("GameCube", nintendo(game_id[:4]), fmt, fields, len(buf), digest(buf), image=buf)
    media.tracks.append(dict(number=1, kind="Data", lba=0, sector_size=2048, sectors=len(buf)//2048))
    fst(media, buf, table)
    media.header["FST SHA-256"] = digest(table)
    layout = struct.unpack_from(">54I", buf, dol)
    sections = [(i, layout[i], layout[i+18], layout[i+36]) for i in range(18) if layout[i+36]]
    if not sections:
        raise ValueError("DOL has no sections")
    media.boot("main.dol", part(buf, dol, max(start + length for _, start, _, length in sections)))
    for i, start, address, length in sections:
        kind = "text" if i < 7 else "data"
        media.section(f".{kind}{i if i < 7 else i-7}", start, length, address, kind)
    media.executable["entry"] = f"0x{struct.unpack_from('>I', buf, dol + 0xe0)[0]:08X}"
    call_spans(media)
    sdk = re.findall(rb"([A-Za-z0-9_]{2,12})\s+(release|debug) build: ([A-Za-z]{3} +\d+ \d{4}) "
                     rb"[\d:]+ \((0x[\da-fA-F]+)\)", media.main)
    groups = {}
    for lib, kind, date, version in sdk:
        key = string(b" ".join((version, kind, date)))
        groups.setdefault(key, set()).add(string(lib))
    media.executable["sdk"] = [f"{k} ({', '.join(sorted(v))})" for k, v in groups.items()]
    media.save = {"Card game / maker": f"{game_id[:4]} / {game_id[4:]}",
                  "Filename candidates": ", ".join(save_candidates(media.main)) or "Unresolved"}
    return media
