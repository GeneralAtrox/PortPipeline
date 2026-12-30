"""EE program images: ELF files, Metrowerks MWo3 overlays, and one ELF that holds a program plus one overlay.

An overlay file starts with a 64-byte header that is loaded with it: the magic "MWo3", the overlay's number, its load
address, text, data and bss sizes, and the start and end of its static-constructor list. Some games pack several in one
archive ("Wpbb", a count, a sector size, then an offset and a size for each).
"""
from dataclasses import dataclass, field
from pathlib import Path
import struct

HEADER = 0x40
RAM = 0x02000000


@dataclass(frozen=True)
class Segment:
    base: int
    data: bytes
    size: int          # in memory; what is past the data is bss

    @property
    def end(self):
        return self.base + self.size


@dataclass
class Image:
    segments: list
    entry: int = 0
    symbols: list = field(default_factory=list)   # (address, size, name) of functions, when the file has them
    relocations: list = field(default_factory=list)   # (address, type, symbol value)
    code: dict = field(default_factory=dict)      # words already fetched

    def find(self, address):
        for seg in self.segments:
            if seg.base <= address < seg.base + len(seg.data):
                return seg
        return None

    def byte(self, address):
        seg = self.find(address)
        return None if seg is None else seg.data[address - seg.base]

    def word(self, address):
        known = self.code.get(address)
        if known is not None:
            return known
        seg = self.find(address)
        if seg is None or address % 4 or address - seg.base + 4 > len(seg.data):
            raise ValueError(f"unmapped code at {address:08x}")
        known = self.code[address] = int.from_bytes(seg.data[address - seg.base:address - seg.base + 4], "little")
        return known

    def words(self):
        for seg in self.segments:
            count = len(seg.data) // 4
            yield from zip(range(seg.base, seg.base + 4*count, 4), struct.unpack_from(f"<{count}I", seg.data))


def parse_elf(raw):
    if raw[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError("not a little-endian ELF32 file")
    head = struct.unpack_from("<16sHHIIIIIHHHHHH", raw)
    _, _, machine, _, entry, phoff, shoff, _, _, phsize, phnum, shsize, shnum, _ = head
    if machine != 8:
        raise ValueError(f"ELF machine {machine}, not MIPS")
    segments = []
    for i in range(phnum):
        kind, offset, address, _, filesz, memsz, _, _ = struct.unpack_from("<8I", raw, phoff + i*phsize)
        if kind == 1 and filesz:
            if offset + filesz > len(raw):
                raise ValueError("ELF segment runs past the file")
            segments.append(Segment(address, raw[offset:offset+filesz], max(memsz, filesz)))
    image = Image(segments, entry)
    sections = [struct.unpack_from("<10I", raw, shoff + i*shsize) for i in range(shnum)]
    for sec in sections:
        if sec[1] == 2:
            read_symbols(raw, sec, sections[sec[6]], image)
    return image


def read_symbols(raw, sec, strings, image):
    for off in range(sec[4], sec[4] + sec[5], 16):
        name, value, size, info, _, _ = struct.unpack_from("<IIIBBH", raw, off)
        if info & 15 == 2 and size:
            start = strings[4] + name
            image.symbols.append((value, size, raw[start:raw.index(b"\0", start)].decode("latin1")))
    image.symbols = sorted(set(image.symbols))


def parse_overlay(raw):
    if raw[:4] != b"MWo3":
        raise ValueError("not an MWo3 overlay")
    number, base, text, data, bss, ctor, ctor_end = struct.unpack_from("<7I", raw, 4)
    size = HEADER + text + data
    if size > len(raw):
        raise ValueError("overlay runs past the file")
    if base % 16 or base + size + bss > RAM:
        raise ValueError("overlay does not fit in memory")
    return dict(number=number, base=base, text=text, data=data, bss=bss, ctors=(ctor, ctor_end),
                segment=Segment(base, raw[:size], size + bss))


def overlays(raw):
    """Every overlay of a file: one MWo3 file, or an archive of them. In file order, each with its offset."""
    if raw[:4] == b"MWo3":
        return [dict(parse_overlay(raw), offset=0)]
    if raw[:4] != b"Wpbb":
        raise ValueError("neither an MWo3 overlay nor an archive of them")
    count, = struct.unpack_from("<I", raw, 4)
    rows = []
    for i in range(count):
        offset, size = struct.unpack_from("<2I", raw, 8 + 8*i)
        if offset + size > len(raw):
            raise ValueError("overlay archive entry runs past the file")
        rows.append(dict(parse_overlay(raw[offset:offset+size]), offset=offset))
    return rows


def link(main, overlay):
    """One ELF of the program's loaded segments and one overlay, so a project has one binary and one hash."""
    image = parse_elf(main)
    seg = overlay["segment"]
    for old in image.segments:
        if seg.base < old.end and old.base < seg.end:
            raise ValueError(f"overlay at {seg.base:08x} overlaps the program's segment at {old.base:08x}")
    segments = [*image.segments, seg]
    flags = struct.unpack_from("<I", main, 36)[0]
    offset = (52 + 32*len(segments) + 127) & ~127
    heads, body = b"", b""
    for s in segments:
        heads += struct.pack("<8I", 1, offset + len(body), s.base, s.base, len(s.data), s.size, 7, 128)
        body += s.data + bytes(-len(s.data) % 128)
    ident = b"\x7fELF\x01\x01\x01".ljust(16, b"\0")
    head = struct.pack("<16sHHIIIIIHHHHHH", ident, 2, 8, 1, image.entry, 52, 0, flags, 52, 32, len(segments), 40, 0, 0)
    return (head + heads).ljust(offset, b"\0") + body


def load(path):
    return parse_elf(Path(path).read_bytes())
