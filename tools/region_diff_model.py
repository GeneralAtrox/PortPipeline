"""Shared read-only inputs, file records and executable measurements for region_diff.

Nearest existing: tools/census_diff.py - compares catalog workspaces without reading media.
"""
import hashlib
import mmap
import re
from dataclasses import dataclass, field
from pathlib import Path

BLOCK = 1024 * 1024


def mapped(stack, path):
    with path.open("rb") as f:
        if not path.stat().st_size:
            raise ValueError(f"Empty input: {path.name}")
        return stack.enter_context(mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ))


def part(buf, offset, size):
    if offset < 0 or size < 0 or offset + size > len(buf):
        raise ValueError(f"Extent outside image at 0x{offset:X} ({size:,} bytes)")
    return buf[offset:offset + size]


def string(buf):
    return " ".join(buf.split(b"\0", 1)[0].decode("shift_jis", "replace").split())


def digest(data):
    return hashlib.sha256(data).hexdigest()


def fingerprint(read, size):
    h = hashlib.sha256()
    for i in range(0, size, BLOCK):
        block = read(i, min(BLOCK, size - i))
        if len(block) != min(BLOCK, size - i):
            raise ValueError("Short file read")
        h.update(block)
    return h.hexdigest()


def binary(data, name):
    return dict(name=name, size=len(data), sha256=digest(data), sections={}, sdk=[])


def nintendo(code):
    return {"E": "USA", "J": "Japan", "P": "Europe", "D": "Germany", "F": "France",
            "I": "Italy", "S": "Spain", "K": "Korea", "U": "Australia"}.get(code[-1:], "Unknown")


@dataclass
class Media:
    console: str
    region: str
    format: str
    header: dict
    size: int
    sha256: str | None
    tracks: list = field(default_factory=list)
    files: dict = field(default_factory=dict)
    readers: dict = field(default_factory=dict)
    main: bytes = b""
    executable: dict = field(default_factory=dict)
    functions: dict = field(default_factory=dict)
    image: object = None
    save: dict = field(default_factory=dict)
    label: str = ""
    filesystem: bool = True

    def file(self, name, size, read, available=None, offset=None):
        if not name or name in self.files:
            raise ValueError(f"Empty or duplicate file path: {name}")
        info = dict(size=size, sha256=None)
        if available is not None and available < size:
            info.update(available=available, offset=offset)
        else:
            info["sha256"] = fingerprint(read, size)
            self.readers[name] = read
        self.files[name] = info

    def extent(self, name, buf, start, size):
        self.file(name, size, lambda i, n: part(buf, start + i, n),
                  max(0, len(buf) - start), start)

    def boot(self, name, data=None):
        if data is None:
            if name not in self.readers:
                raise ValueError(f"Boot file missing or incomplete: {name}")
            data = self.readers[name](0, self.files[name]["size"])
        if not data:
            raise ValueError("Empty boot executable")
        self.main = data
        self.executable = binary(data, name)

    def section(self, name, offset, size, address, kind):
        data = part(self.main, offset, size)
        self.executable["sections"][name] = dict(offset=offset, size=size, address=address,
                                                  kind=kind, sha256=digest(data))

    def public(self):
        # Whitelist deliberately excludes the buffers, source locations and callback objects.
        return dict(console=self.console, region=self.region, label=self.label, format=self.format,
                    size=self.size, sha256=self.sha256, header=self.header, tracks=self.tracks,
                    filesystem=self.filesystem, files=self.files, main_binary=self.executable, save=self.save)


# Fold the XOR of each byte to its low bit, then count those bits in C.
LOW_BITS = int.from_bytes(b"\x01" * BLOCK, "little")


def delta(left, right, a, b, ranges=False):
    common = min(a, b)
    total = abs(a - b)
    runs = []

    def run(start, end):
        if runs and runs[-1][1] == start:
            runs[-1][1] = end
        elif len(runs) <= 32:
            runs.append([start, end])

    for pos in range(0, common, BLOCK):
        n = min(BLOCK, common - pos)
        x, y = left(pos, n), right(pos, n)
        if x == y:
            continue
        diff = int.from_bytes(x, "little") ^ int.from_bytes(y, "little")
        bits = diff | (diff >> 4)
        bits |= bits >> 2
        total += ((bits | (bits >> 1)) & LOW_BITS).bit_count()
        if ranges and len(runs) <= 32:
            for m in re.finditer(rb"[^\0]+", diff.to_bytes(n, "little")):
                run(pos + m.start(), pos + m.end())
                if len(runs) > 32:
                    break
    if a != b:
        run(common, max(a, b))
    result = dict(differing_bytes=total, tail_bytes=abs(a - b))
    if ranges:
        result.update(ranges=runs[:32], more_ranges=len(runs) > 32)
    return result


def byte_delta(a, b, ranges=False):
    return delta(lambda i, n: a[i:i+n], lambda i, n: b[i:i+n], len(a), len(b), ranges)


def save_candidates(data):
    names = re.findall(rb"(?<![A-Za-z0-9_])[A-Za-z0-9_-]{2,24}\.(?:sav|vms|vmi|gci|dat|___)\x00", data, re.I)
    return sorted({s[:-1].decode("ascii") for s in names
                   if not s.lower().endswith(b".dat\0") or b"save" in s.lower()})[:12]
