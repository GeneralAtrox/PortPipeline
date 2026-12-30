"""In-memory Layer A adapters. Inspect a data file with save_containers.py FILE [--kind ...].

Nearest existing: tools/save_sweep_seal.py - field-level checksums only, no filesystem adapters.
"""
import argparse
import hmac
import json
import struct
import tempfile
from pathlib import Path, PureWindowsPath

from save_pak import format_mpk, inject_note, replace_note, unpack_mpk
from save_vmu import VMUFile, inspect_vms, pack_vmu, replace_vmu, seal_vms, unpack_vmu


def _blocks(size, cart):
    width = 512 if cart else 64
    return 1 + (size + width - 1) // width


def _validate_dir(entry, data):
    if len(entry) != 34 or not entry[0] or entry[23] > 5:
        raise ValueError("invalid BupDir")
    size, blocks = struct.unpack_from(">IH", entry, 28)
    if size != len(data):
        raise ValueError("inconsistent BupDir length")
    return blocks


def unpack_bup(raw):
    """External Vmem files carry a packed BIOS directory at +16."""
    if len(raw) < 64 or raw[:4] != b"Vmem":
        raise ValueError("invalid Vmem header")
    entry, data = raw[16:50], raw[64:]
    blocks = _validate_dir(entry, data)
    # External BIOS media have variable page widths and may leave block count unset.
    # Account for the 4-byte block tags, 30-byte header and 2-byte chain entries.
    sizes = {0, _blocks(len(data), False), _blocks(len(data), True)}
    for width in (64, 256, 512, 1024):
        sizes.add((len(data) + 30 + width - 7) // (width - 6))
    if blocks not in sizes:
        raise ValueError("invalid external BUP block count")
    return entry, data


def pack_bup(entry, data, template=None):
    head = bytearray(b"Vmem" + bytes(60) if template is None else template[:64])
    if len(head) != 64:
        raise ValueError("short Vmem template")
    head[16:50] = entry
    raw = bytes(head) + data
    unpack_bup(raw)
    return raw


def pack_sbup(files, *, cart=False):
    """Convert a sequence of (BupDir, payload) pairs to sat_bup.c geometry."""
    files = list(files)
    out = bytearray(struct.pack(">4sI", b"SBUP", len(files)))
    used, names = 2, set()
    for entry, data in files:
        _validate_dir(entry, data)
        count = _blocks(len(data), cart)
        used += count
        name = entry[:12].split(b"\0")[0]
        if len(files) > 128 or used > (1024 if cart else 512) or name in names:
            raise ValueError("SBUP full or duplicate name")
        names.add(name)
        out += entry[:32] + struct.pack(">HI", count, len(data)) + data
    return bytes(out)


def unpack_sbup(raw, *, cart=False):
    if len(raw) < 8 or raw[:4] != b"SBUP":
        raise ValueError("invalid SBUP header")
    pos, files = 8, []
    for _ in range(int.from_bytes(raw[4:8], "big")):
        if pos + 38 > len(raw):
            raise ValueError("short SBUP directory")
        size = struct.unpack_from(">I", raw, pos + 34)[0]
        files.append((raw[pos:pos + 34], raw[pos + 38:pos + 38 + size]))
        pos += 38 + size
    if pos != len(raw) or pack_sbup(files, cart=cart) != raw:
        raise ValueError("invalid SBUP blocks or trailing bytes")
    return files


def pack_gci(header, payload):
    if len(header) != 64 or not payload or len(payload) % 8192 or len(payload) // 8192 > 65535:
        raise ValueError("expected 64-byte GCI header and whole card blocks")
    return header[:56] + struct.pack(">H", len(payload) // 8192) + header[58:] + payload


def unpack_gci(raw):
    header, payload = raw[:64], raw[64:]
    if pack_gci(header, payload) != raw:
        raise ValueError("GCI block count differs")
    return header, payload


def card_gcis(raw):
    """Extract GCI files from the latest valid directory and BAT copies of a raw card."""
    from save_sweep_seal import seal
    block = 8192
    if len(raw) % block or not 5 < len(raw) // block <= 4096:
        raise ValueError("invalid GameCube card geometry")

    def word(data, pos):
        return struct.unpack_from(">H", data, pos)[0]

    def latest(first, counter, start, end, check):
        best = None
        for i in (first, first + 1):
            sector = raw[i * block:(i + 1) * block]
            sealed = bytearray(sector)
            seal(sealed, dict(algorithm="gc_card_dual_sum16_be", start=start, end=end, target=check), int, None)
            if sealed != sector:
                continue
            if best is None or 0 < (word(sector, counter) - word(best, counter)) % 65536 < 32768:
                best = sector
        if best is None:
            raise ValueError("invalid GameCube directory or BAT checksums")
        return best

    directory = latest(1, 0x1ffa, 0, 0x1ffc, 0x1ffc)
    bat = latest(3, 4, 4, block, 0)
    seen = set()
    for pos in range(0, 127 * 64, 64):
        entry = directory[pos:pos + 64]
        if entry[0] == 255:
            continue
        current, count = struct.unpack_from(">HH", entry, 54)
        pieces = []
        for _ in range(count):
            if current in seen or not 5 <= current < len(raw) // block:
                raise ValueError("invalid GameCube file chain")
            seen.add(current)
            pieces.append(raw[current * block:(current + 1) * block])
            current = word(bat, 2 * current)
        if current != 65535:
            raise ValueError("unterminated GameCube file chain")
        yield entry[8:40].split(b"\0")[0].decode("latin1"), pack_gci(entry, b"".join(pieces))


def xbox_span(raw, layout):
    """Return start, end and digest offset. Raw files have no signature."""
    if layout == "raw":
        return 0, len(raw), None
    if layout == "header" and len(raw) > 24 and int.from_bytes(raw[:4], "little") == len(raw):
        return 24, len(raw), 4
    if layout == "trailer" and len(raw) > 20:
        return 0, len(raw) - 20, len(raw) - 20
    if (layout == "framed" and raw[:4] == b"AAAA" and raw[-28:-20] == b"ZZZZ\x14\0\0\0"
            and len(raw) > 36 and int.from_bytes(raw[4:8], "little") == len(raw) - 36):
        return 8, len(raw) - 28, len(raw) - 20
    raise ValueError("inconsistent Xbox save layout")


def xbox_resign(raw, layout):
    start, end, pos = xbox_span(raw, layout)
    if pos is None:
        return raw
    return raw[:pos] + hmac.digest(bytes(16), raw[start:end], "sha1") + raw[pos + 20:]


def xbox_verify(raw, layout):
    return None if layout == "raw" else hmac.compare_digest(raw, xbox_resign(raw, layout))


def _member(name):
    path = PureWindowsPath(name)
    if (not path.parts or path.anchor or path.as_posix() != name or
            any(p in (".", "..") or p.endswith((" ", ".")) or PureWindowsPath(p).is_reserved()
                or any(c in '\\/:*?"<>|' or ord(c) < 32 for c in p) for p in path.parts)):
        raise ValueError("invalid package member")
    return Path(*path.parts)


def xcontent_record(name, display, content_type=1):
    _member(name)
    desc = display.encode("utf-16-be")
    if "/" in name or len(name.encode("ascii")) > 42 or len(desc) > 256 or content_type not in (1, 2):
        raise ValueError("invalid XCONTENT_DATA")
    return struct.pack(">II256s44s", 1, content_type, desc, name.encode("ascii"))


def unpack_record(raw):
    if len(raw) != 308:
        raise ValueError("expected 308-byte XCONTENT_DATA")
    dev, kind, desc, name = struct.unpack(">II256s44s", raw)
    name = name.split(b"\0")[0].decode("ascii")
    display = desc.decode("utf-16-be").split("\0")[0]
    if dev != 1:
        raise ValueError("expected virtual HDD")
    xcontent_record(name, display, kind)
    return dict(name=name, display=display, content_type=kind)


def pack_xcontent(root, record, files):
    root = Path(root)
    dest = root / unpack_record(record)["name"]
    root.mkdir(parents=True, exist_ok=True)
    if dest.exists():
        raise FileExistsError(dest)
    with tempfile.TemporaryDirectory(dir=root) as tmp:
        folder = Path(tmp) / "package"
        folder.mkdir()
        (folder / "_xcontent").write_bytes(record)
        for name, data in files.items():
            path = folder / _member(name)
            path.parent.mkdir(parents=True, exist_ok=True)
            with path.open("xb") as out:
                out.write(data)
        folder.rename(dest)
    return dest


def unpack_xcontent(folder):
    folder = Path(folder)
    record = (folder / "_xcontent").read_bytes()
    unpack_record(record)
    files = {p.relative_to(folder).as_posix(): p.read_bytes() for p in sorted(folder.rglob("*"))
             if p.is_file() and p != folder / "_xcontent"}
    return record, files


def inspect(path, kind=None):
    if path.is_dir():
        record, files = unpack_xcontent(path)
        return dict(**unpack_record(record), files=list(files))
    raw = path.read_bytes()
    kind = kind or path.suffix.lower().lstrip(".")
    if kind in ("vms", "dci", "vmi"):
        if kind == "vmi":
            if len(raw) != 108:
                raise ValueError("short VMI")
            return dict(resource=raw[80:88].rstrip(b"\0").decode("latin1"),
                        name=raw[88:100].rstrip(b"\0").decode("latin1"),
                        size=int.from_bytes(raw[104:], "little"))
        return inspect_vms(VMUFile.from_dci(raw).data if kind == "dci" else raw)
    if kind == "gci":
        header, data = unpack_gci(raw)
        return dict(name=header[8:40].rstrip(b"\0").decode("latin1"), size=len(data))
    if kind == "mpk":
        return {i: len(data) for i, (_, data) in unpack_mpk(raw).items()}
    if kind == "bup" or raw.startswith(b"SBUP"):
        files = [unpack_bup(raw)] if kind == "bup" else unpack_sbup(raw, cart="cart" in path.stem)
        return {d[:12].rstrip(b"\0").decode("latin1"): len(data) for d, data in files}
    if kind in ("header", "trailer", "framed", "raw"):
        return dict(verified=xbox_verify(raw, kind), span=xbox_span(raw, kind))
    if raw.startswith(b"CON "):
        import sys
        sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "targets/xbox360_ppc/tools"))
        from stfs import Package
        pkg = Package(path)
        with pkg.fh:
            pkg.verify_tree()
            return pkg.files
    return {f.name.decode("latin1"): inspect_vms(f.data) for f in unpack_vmu(raw)}


def unpack(path, dest, kind, *, cart=False, channel=0):
    """Export files with index-based names. No guest path becomes a host path."""
    raw = path.read_bytes()
    files = {}
    if kind == "vmu":
        for i, f in enumerate(unpack_vmu(raw)):
            files[f"{i:03}.dci"] = f.dci()
    elif kind == "dci":
        f = VMUFile.from_dci(raw)
        files = {"data.vms": f.data, "data.vmi": f.vmi(), "entry.bin": f.entry}
    elif kind == "sbup":
        for i, pair in enumerate(unpack_sbup(raw, cart=cart)):
            files[f"{i:03}.bup"] = pack_bup(*pair)
    elif kind == "mpk":
        for slot, (entry, data) in unpack_mpk(raw, channel).items():
            files[f"{slot:02}.entry"] = entry
            files[f"{slot:02}.data"] = data
    elif kind == "gci":
        files["header.bin"], files["payload.bin"] = unpack_gci(raw)
    elif kind == "bup":
        unpack_bup(raw)
        files = {"header.bin": raw[:64], "payload.bin": raw[64:]}
    elif kind in ("header", "framed", "trailer", "raw"):
        start, end, _ = xbox_span(raw, kind)
        files = {"header.bin": raw[:start], "payload.bin": raw[start:end], "footer.bin": raw[end:]}
    else:
        raise ValueError("expected vmu/dci, sbup/bup, mpk, gci or an Xbox layout")
    dest.mkdir()
    for name, data in files.items():
        (dest / name).write_bytes(data)


def pack(folder, kind, *, cart=False, channel=0):
    """Pack an export folder. VMU also accepts VMS/VMI pairs."""
    if kind == "vmu":
        saves = [VMUFile.from_dci(p.read_bytes()) for p in sorted(folder.glob("*.dci"))]
        for p in sorted(folder.glob("*.vms")):
            saves.append(VMUFile.from_vms(p.read_bytes(), vmi=p.with_suffix(".vmi").read_bytes()))
        return pack_vmu(saves)
    if kind == "dci":
        data = (folder / "data.vms").read_bytes()
        entry = folder / "entry.bin"
        if entry.exists():
            return VMUFile(entry.read_bytes(), data).dci()
        return VMUFile.from_vms(data, vmi=(folder / "data.vmi").read_bytes()).dci()
    if kind == "sbup":
        return pack_sbup([unpack_bup(p.read_bytes()) for p in sorted(folder.glob("*.bup"))], cart=cart)
    if kind == "mpk":
        template = folder / "template.mpk"
        image = template.read_bytes() if template.exists() else format_mpk()
        for p in sorted(folder.glob("*.entry")):
            image = inject_note(image, p.read_bytes(), p.with_suffix(".data").read_bytes(),
                                slot=int(p.stem), channel=channel)
        return image
    head = (folder / "header.bin").read_bytes()
    payload = (folder / "payload.bin").read_bytes()
    if kind == "gci":
        return pack_gci(head, payload)
    if kind == "bup":
        return pack_bup(head[16:50], payload, head)
    return xbox_resign(head + payload + (folder / "footer.bin").read_bytes(), kind)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("file", type=Path)
    parser.add_argument("--kind", help="format (vmu, sbup...) or Xbox layout (header, framed, trailer, raw)")
    parser.add_argument("--cart", action="store_true", help="use Saturn cartridge geometry")
    parser.add_argument("--channel", type=int, default=0, help="Controller Pak index")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--unpack", type=Path, metavar="NEW_FOLDER")
    group.add_argument("--pack", type=Path, metavar="NEW_FILE", help="input is a folder of exported files")
    group.add_argument("--reseal", type=Path, metavar="NEW_FILE", help="VMS or virtual Xbox signature")
    args = parser.parse_args(argv)
    kind = args.kind or (args.pack or args.file).suffix.lower().lstrip(".")
    if args.unpack:
        unpack(args.file, args.unpack, kind, cart=args.cart, channel=args.channel)
    elif args.pack or args.reseal:
        if args.pack:
            data = pack(args.file, kind, cart=args.cart, channel=args.channel)
        else:
            raw = args.file.read_bytes()
            data = seal_vms(raw) if kind == "vms" else xbox_resign(raw, kind)
        with (args.pack or args.reseal).open("xb") as f:
            f.write(data)
    else:
        print(json.dumps(inspect(args.file, args.kind), indent=2))


if __name__ == "__main__":
    main()
