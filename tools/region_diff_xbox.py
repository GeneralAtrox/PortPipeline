"""Read original Xbox and Xbox 360 media, executable metadata and static library versions.

Nearest existing: targets/xbox360_ppc/tools/xiso.py - extracts disc files without normalizing XBE and XEX metadata.
"""
import hashlib
import struct

from region_diff_model import Media, digest, part, save_candidates, string

MAGIC = b"MICROSOFT*XBOX*MEDIA"


def libraries(data, off, count, order):
    result = set()
    for i in range(count):
        raw, major, minor, build, flags = struct.unpack_from(order+"8s4H", data, off+i*16)
        result.add(f"{string(raw)} {major}.{minor}.{build}")
    return sorted(result)


def xbe(m):
    data = m.main
    base, _, _, _, _, cert, count, sections = struct.unpack_from("<8I", data, 0x104)
    cert -= base
    header = part(data, cert, 0xb0)
    title = header[12:92].decode("utf-16-le", "replace").split("\0")[0]
    title_id = f"{struct.unpack_from('<I', header, 8)[0]:08X}"
    region, _, disc, version = struct.unpack_from("<4I", header, 0xa0)
    m.region = {1: "USA", 2: "Japan", 4: "Europe"}.get(region & 7, f"Mask {region:08X}")
    m.console = "Xbox"
    m.header.update({"Internal title": title, "Title ID": title_id, "Version": version,
                     "Disc number": disc, "Region mask": f"{region:08X}"})
    for i in range(count):
        flags, addr, _, offset, size, ptr = struct.unpack_from("<6I", data, sections-base+i*56)
        name = string(data[ptr-base:ptr-base+32]) if ptr >= base else ""
        m.section(f"{i} {name}", offset, size, addr, "executable" if flags & 4 else "data")
    n, addr = struct.unpack_from("<II", data, 0x160)
    m.executable["sdk"] = libraries(data, addr-base, n, "<")


def version(v):
    return f"{v >> 28}.{(v >> 24) & 15}.{(v >> 8) & 65535}.{v & 255}"


def xex(m):
    data = m.main
    security, n = struct.unpack_from(">II", data, 16)
    hdr = dict(struct.unpack_from(">II", data, 24+8*i) for i in range(n))
    m.console = "Xbox 360"
    m.header["Title ID"] = "Unknown"
    if off := hdr.get(0x40006):
        media, v, base, title, _, _, disc, total, save = struct.unpack_from(">4I4BI", data, off)
        m.header.update({"Title ID": f"{title:08X}", "Media ID": f"{media:08X}", "Version": version(v),
                         "Base version": version(base), "Disc": f"{disc} / {total}"})
        m.save["Savegame ID"] = f"{save:08X}"
    if off := hdr.get(0x200ff):
        size = struct.unpack_from(">I", data, off)[0]
        m.executable["sdk"] = libraries(data, off+4, (size-4)//16, ">")
    if 0x10100 in hdr:
        m.executable["entry"] = f"0x{hdr[0x10100]:08X}"
    if not security:
        return
    flags, address = struct.unpack_from(">II", data, security+0x10c)
    mask = struct.unpack_from(">I", data, security+0x178)[0]
    m.header["Region mask"] = f"{mask:08X}"
    m.region = {0xff: "USA", 0xff00: "Japan", 0xff0000: "Europe",
                0xffffffff: "Worldwide", 0xffffff: "Worldwide"}.get(mask, f"Mask {mask:08X}")
    count = struct.unpack_from(">I", data, security+0x180)[0]
    for i in range(count):
        value, sha1 = struct.unpack_from(">I20s", data, security+0x184+24*i)
        length = (value >> 4) * (4096 if flags & 0x10000000 else 65536)
        kind = {1: "code", 2: "data", 3: "read-only"}.get(value & 15, "other")
        m.executable["sections"][f"Pages {i}"] = dict(kind=kind, size=length, address=address,
                                                     declared_sha1=sha1.hex())
        address += length


def xiso(m, buf):
    for base in (0, 0x18300000, 0x0fd90000, 0x02080000):
        vd = buf[base+65536:base+67584]
        if vd[:20] == MAGIC and vd[-20:] == MAGIC:
            break
    else:
        raise ValueError("No GameCube or Xbox filesystem signature")
    sector, size = struct.unpack_from("<II", vd, 20)
    pending = [(sector, size, "")]
    visited = set()
    while pending:
        sector, size, prefix = pending.pop()
        if not size:
            continue
        if sector in visited:
            raise ValueError("Repeated XDVDFS directory")
        visited.add(sector)
        table = part(buf, base+sector*2048, size)
        todo, seen = [0], set()
        while todo:
            pos = todo.pop()
            if pos in seen:
                raise ValueError("Cyclic XDVDFS entry")
            seen.add(pos)
            left, right, start, n, flags, length = struct.unpack_from("<HHIIBB", table, pos)
            if left == 65535:
                continue
            name = prefix + part(table, pos+14, length).decode("cp1252", "replace")
            todo.extend(k*4 for k in (left, right) if k)
            if flags & 16:
                pending.append((start, n, name+"/"))
            else:
                m.extent(name, buf, base+start*2048, n)


def directory(m, folder):
    def read(path, i, n):
        with path.open("rb") as f:
            f.seek(i)
            return f.read(n)

    manifest = hashlib.sha256()
    for p in sorted(folder.rglob("*")):
        if not p.is_file() or p.is_symlink():
            continue
        name = p.relative_to(folder).as_posix()
        size = p.stat().st_size
        m.file(name, size, lambda i, n, path=p: read(path, i, n))
        m.size += size
        manifest.update(name.encode("utf-8") + b"\0" + bytes.fromhex(m.files[name]["sha256"]))
    m.sha256 = manifest.hexdigest()


def xbox(path, buf=None):
    m = Media("", "Unknown", "XISO", {}, 0, None)
    if buf is not None:
        m.size, m.sha256 = len(buf), digest(buf)
        m.tracks.append(dict(kind="Data", number=1, lba=0, sectors=len(buf)//2048, sector_size=2048))
        xiso(m, buf)
    elif path.is_dir():
        m.format = "Directory manifest"
        directory(m, path)
    else:
        m.filesystem = False
        data = path.read_bytes()
        m.format = path.suffix[1:].upper()
        m.size, m.sha256 = len(data), digest(data)
        m.boot("Standalone " + m.format, data)
    if m.filesystem:
        default = next((n for n in m.files if n.lower() in ("default.xbe", "default.xex")), None)
        if not default:
            raise ValueError("Expected default.xbe or default.xex in the game root")
        m.boot(default)
    if m.main[:4] == b"XBEH":
        xbe(m)
    elif m.main[:4] == b"XEX2":
        xex(m)
    else:
        raise ValueError("Expected XBEH or XEX2")
    m.save["Title ID"] = m.header["Title ID"]
    m.save["Filename candidates"] = ", ".join(save_candidates(m.main)) or "Unresolved"
    return m
