"""Reversible directory redirects for 2048-byte-sector XDVDFS and ISO-9660 images.

Nearest existing: port/base/qa_force.c redirects native file opens. Here only
the extent and length change, preserving names, tree links and attributes.
The CLI and emulator context always operate on a private image, never the source.
"""
import argparse
from contextlib import contextmanager
from pathlib import Path
import re
import shutil
import sys
import struct
import tempfile

SECTOR = 2048
MAGIC = b"MICROSOFT*XBOX*MEDIA"


def qcow2(base, out):
    """Empty qcow2 v2, one 64 KiB cluster each for header, L1, refcount table and block."""
    backing = str(Path(base).resolve()).encode("utf-8")
    with Path(base).open("rb") as f:
        header = f.read(32)
    if len(header) != 32 or header[:4] != b"QFI\xfb":
        raise ValueError("invalid qcow2 backing file")
    size = int.from_bytes(header[24:], "big")
    cluster = 65536
    entries = (size + (1 << 29) - 1) >> 29
    if not 0 < entries <= cluster // 8 or len(backing) > 1023:
        raise ValueError("unsupported qcow2 geometry")
    data = bytearray(4 * cluster)
    struct.pack_into(">IIQIIQIIQQIIQ", data, 0, 0x514649fb, 2, 96, len(backing), 16,
                     size, 0, entries, cluster, cluster * 2, 1, 0, 0)
    struct.pack_into(">II5s", data, 72, 0xe2792aca, 5, b"qcow2")
    data[96:96 + len(backing)] = backing
    struct.pack_into(">Q", data, cluster * 2, cluster * 3)
    struct.pack_into(">4H", data, cluster * 3, 1, 1, 1, 1)
    with Path(out).open("xb") as f:
        f.write(data)


class Disc:
    def __init__(self, stream, first_lba=0):
        self.stream = stream
        self.size = stream.seek(0, 2)
        for base in (0, 0xFD90000, 0x2080000, 0x18300000):
            pos = base + 32 * SECTOR
            if pos + 32 <= self.size and self.read(pos, 20) == MAGIC:
                self.base, self.xbox = base, True
                self.root = struct.unpack("<II", self.read(pos + 20, 8))
                return
        self.base, self.xbox = -first_lba * SECTOR, False
        for sector in range(16, min(self.size // SECTOR, 80)):
            pvd = self.read(sector * SECTOR, SECTOR)
            if pvd[1:6] != b"CD001" or pvd[0] == 255:
                break
            if pvd[0] == 1:
                if int.from_bytes(pvd[128:130], "little") != SECTOR:
                    raise ValueError("unsupported ISO block size")
                self.root = self.extent(pvd[156:])
                return
        raise ValueError("expected XDVDFS or ISO-9660 with 2048-byte sectors")

    def read(self, pos, size):
        if pos < 0 or pos + size > self.size:
            raise ValueError("extent outside image")
        self.stream.seek(pos)
        data = self.stream.read(size)
        if len(data) != size:
            raise ValueError("truncated image")
        return data

    def extent(self, rec):
        if self.xbox:
            return struct.unpack_from("<II", rec, 4)
        if rec[1] or rec[25] & 128 or any(rec[26:28]):
            raise ValueError("extended, multi-extent or interleaved file")
        return struct.unpack_from("<I", rec, 2)[0], struct.unpack_from("<I", rec, 10)[0]

    def entries(self, sector, size):
        start = self.base + sector * SECTOR
        if start + size > self.size:
            raise ValueError("truncated directory")
        if self.xbox:
            pending, visited = [0], set()
            while pending:
                n = pending.pop()
                if n in visited or n + 14 > size:
                    raise ValueError("invalid XDVDFS directory tree")
                visited.add(n)
                rec = self.read(start + n, 14)
                if not rec[13] or n + 14 + rec[13] > size:
                    raise ValueError("invalid XDVDFS name")
                pending.extend(4 * i for i in struct.unpack_from("<HH", rec) if i)
                name = self.read(start + n + 14, rec[13])
                yield start + n, name, bool(rec[12] & 16), rec
        else:
            n = 0
            while n < size:
                length = self.read(start + n, 1)[0]
                if length == 0:
                    n += SECTOR - n % SECTOR
                    continue
                if length < 34 or n + length > size:
                    raise ValueError("invalid ISO directory record")
                rec = self.read(start + n, length)
                if 33 + rec[32] > length:
                    raise ValueError("invalid ISO name")
                yield start + n, rec[33:33 + rec[32]], bool(rec[25] & 2), rec
                n += length

    def lookup(self, path):
        parts = path.replace("\\", "/").split(":")[-1].strip("/").split("/")
        where = self.root
        for index, part in enumerate(parts):
            for pos, name, is_dir, rec in self.entries(*where):
                if name.split(b";")[0].lower() != part.split(";")[0].encode("ascii").lower():
                    continue
                if is_dir != (index < len(parts) - 1):
                    raise ValueError(f"wrong entry type for {path}")
                where = self.extent(rec)
                # On a GD-ROM the actual asset can be in a later track.
                if self.base >= 0 and self.base + where[0] * SECTOR + where[1] > self.size:
                    raise ValueError("file outside image")
                break
            else:
                raise FileNotFoundError(path)
        return pos, self.read(pos, 32)

    def plan(self, rules):
        changes = {}
        for rule in rules:
            src, dst = rule.split("=", 1)
            pos, old = self.lookup(src)
            _, target = self.lookup(dst)
            if pos in changes:
                raise ValueError(f"duplicate source {src}")
            a, b = (4, 12) if self.xbox else (2, 18)
            changes[pos] = old, old[:a] + target[a:b] + old[b:]
        return changes

    def apply(self, plan, undo=False):
        # Short Xbox entries can share a 32-byte window. Write only changed fields.
        a, b = (4, 12) if self.xbox else (2, 18)
        for pos, pair in plan.items():
            if self.read(pos + a, b - a) != pair[int(undo)][a:b]:
                raise ValueError("directory changed since planning")
        for pos, pair in plan.items():
            self.stream.seek(pos + a)
            self.stream.write(pair[int(not undo)][a:b])
        self.stream.flush()


def sheet_overlay(source, output, rules):
    """Separate-track CUE/GDI. Cook the data track to avoid stale Mode 1 ECC."""
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
    from tools.disc_sheet import read_sheet_text

    text = read_sheet_text(source)
    gdi = source.suffix.lower() == ".gdi"
    high = gdi or bool(re.search(r"(?im)^\s*TRACK\s+0*3\s+MODE1/", text))
    if high:
        from targets.dreamcast_sh4.tools import gdrom
        try:
            number, base, track, offset, size = gdrom.tracks(source)[0]
        except SystemExit as e:
            raise ValueError(str(e)) from e
    else:
        from targets.saturn_sh2.tools import satdisc
        try:
            track, size = satdisc.data_track(source)
        except SystemExit as e:
            raise ValueError(str(e)) from e
        number, base, offset = 1, 0, 0
    if offset:
        raise ValueError("the first data track must start at offset zero")
    local = output.parent / "data.iso"
    with track.open("rb") as src, local.open("x+b") as dst:
        while data := src.read(size * 1024):
            if len(data) % size:
                raise ValueError("partial CD sector")
            if size == SECTOR:
                dst.write(data)
            else:
                if any(mode != 1 for mode in data[15::size]):
                    raise ValueError("only Mode 1 data tracks can be overlaid")
                dst.write(b"".join(data[i:i+SECTOR] for i in range(16, len(data), size)))
        disc = Disc(dst, base)
        disc.apply(disc.plan(rules))
    # Keep track names local, including audio and later data tracks, so a
    # reader with path traversal protection can open the private sheet.
    linked = {}
    def track_name(match):
        src = (source.parent / (match[2] or match[3])).resolve(strict=True)
        if src == track.resolve():
            name = local.name
        else:
            if src not in linked:
                link = output.parent / f"track{len(linked)}{src.suffix}"
                try:
                    link.hardlink_to(src)
                except OSError:
                    shutil.copyfile(src, link)
                linked[src] = link.name
            name = linked[src]
        prefix = match[1]
        if gdi and name == local.name:
            prefix = re.sub(r"2352(\s+)$", r"2048\1", prefix)
        return prefix + '"' + name + '"'

    field = r"\d+[ \t]+\d+[ \t]+\d+[ \t]+\d+" if gdi else "FILE"
    text = re.sub(r'(?im)^([ \t]*' + field + r'\s+)(?:"([^"]+)"|(\S+))', track_name, text)
    if not gdi:
        text = re.sub(rf"(?i)(TRACK\s+0*{number}\s+MODE1/)2352", r"\g<1>2048", text)
    output.write_text(text, encoding="utf-8")


def clone(source, output, rules):
    with Path(source).open("rb") as src:
        plan = Disc(src).plan(rules)
        src.seek(0)
        with Path(output).open("x+b") as dst:
            shutil.copyfileobj(src, dst, 4 << 20)
            Disc(dst).apply(plan)


@contextmanager
def overlay(source, rules, folder=None):
    if not rules:
        yield Path(source)
        return
    with tempfile.TemporaryDirectory(dir=folder, prefix="disc-") as scratch:
        path = Path(scratch) / Path(source).name
        if path.suffix.lower() in (".gdi", ".cue"):
            sheet_overlay(Path(source), path, rules)
        else:
            clone(source, path, rules)
        yield path


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("image", type=Path)
    ap.add_argument("--out", required=True, type=Path)
    ap.add_argument("--qa-vfs", required=True, action="append", metavar="FROM=TO")
    args = ap.parse_args()
    clone(args.image, args.out, args.qa_vfs)
