"""Transplant PORTREC1 player-one input into a matching FlycastRedux Maple bus trace.

Nearest existing: port/tools/emu_capture.py records the .fcmr template, including
the game's exact DMA timing, requests and VMU traffic that a pad log cannot infer.
Use a trace of the same disc and boot route. Flycast rejects divergent DMA.
"""
import argparse
import hashlib
from pathlib import Path
import struct
import zlib

PAD = struct.Struct("<IIIBBbb")


def read_ptrec(path):
    data = Path(path).read_bytes()
    if data[:8] != b"PORTREC1":
        raise ValueError("expected PORTREC1")
    at = 8
    for section in range(5):
        if at + 4 > len(data):
            raise ValueError("truncated PORTREC1 section")
        size, = struct.unpack_from("<I", data, at)
        at += 4
        if at + size > len(data):
            raise ValueError("short PORTREC1 payload")
        if section == 1:
            if size % PAD.size:
                raise ValueError("partial pad entry")
            entries = list(PAD.iter_unpack(data[at:at + size]))
        at += size
    if at + 8 > len(data):
        raise ValueError("missing PORTREC1 counters")
    reads, end = struct.unpack_from("<II", data, at)
    prev, last = -1, 0
    for index, vb, *_ in entries:
        if not prev < index < reads or not last <= vb <= end:
            raise ValueError("invalid pad timeline")
        prev, last = index, vb
    return entries, end


def spans(path, frames=None):
    """Half-open vblank runs, with the last poll winning inside one blank."""
    entries, end = read_ptrec(path)
    stop = end if frames is None else frames
    if not 0 < stop <= end:
        raise ValueError(f"requested {stop} frames of a {end}-blank recording")
    at, pad = 0, (0, 0, 0, 0, 0)
    for _, vb, *values in entries:
        if vb >= stop:
            break
        if at < vb:
            yield at, vb, pad
        at, pad = vb, tuple(values)
    yield at, stop, pad


def transactions(buf):
    if len(buf) < 160 or buf[:8] != b"FCRMAPLE":
        raise ValueError("expected a FlycastRedux Maple trace")
    version, size, endian, flags = struct.unpack_from("<4I", buf, 8)
    count, txs, _, _, _, length, dropped = struct.unpack_from("<7Q", buf, 24)
    if (version not in (1, 2) or (size, endian, flags) != (160, 0x01020304, 1)
            or length != len(buf) - 160 or dropped
            or zlib.crc32(buf[:156]) != int.from_bytes(buf[156:160], "little")
            or hashlib.sha256(memoryview(buf)[160:]).digest() != buf[112:144]):
        raise ValueError("incomplete or damaged Maple trace")
    pos, seen = 160, 0
    for ordinal in range(count):
        if pos + 16 > len(buf):
            raise ValueError("short Maple event")
        kind, length, index = struct.unpack_from("<IIQ", buf, pos)
        end = pos + length
        if index != ordinal or end > len(buf) or not 16 <= length <= 4096:
            raise ValueError("invalid Maple event")
        start = pos + 16
        if kind == 2:
            seen += 1
            if length < 72:
                raise ValueError("short Maple transaction")
            req, resp, bus, port, cmd, flags = struct.unpack_from("<II4B", buf, start + 44)
            if length != 72 + req + resp:
                raise ValueError("invalid Maple packet sizes")
            offset = end - resp
            if (bus, port, cmd, flags) == (0, 5, 9, 1) and resp == 16 and buf[offset] == 8:
                if buf[offset + 4:offset + 8] == b"\0\0\0\1":
                    yield struct.unpack_from("<Q", buf, start + 16)[0], offset + 8
        pos = end
    if pos != len(buf) or seen != txs:
        raise ValueError("incorrect Maple event counts")


def convert(ptrec, template, out, *, first_tick=None, hz=60):
    entries, end = read_ptrec(ptrec)
    buf = bytearray(Path(template).read_bytes())
    i = count = 0
    pad = (0, 0, 0, 0, 0)
    for tick, offset in transactions(buf):
        if first_tick is None:
            first_tick = tick
        vb = ((tick - first_tick) * hz + 100_000_000) // 200_000_000
        if vb < 0 or vb > end:
            continue
        while i < len(entries) and entries[i][1] <= vb:
            pad = entries[i][2:]
            i += 1
        buttons, left, right, x, y = pad
        struct.pack_into("<H4B", buf, offset, 0xffff ^ (buttons & 0x6fe), right, left, x + 128, y + 128)
        count += 1
    if not count or i < len(entries):
        raise ValueError("template lacks controller polls covering the recorded input")
    buf[112:144] = hashlib.sha256(memoryview(buf)[160:]).digest()
    struct.pack_into("<I", buf, 156, zlib.crc32(buf[:156]))
    Path(out).write_bytes(buf)
    return count


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ptrec", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--template", required=True, type=Path)
    parser.add_argument("--first-tick", type=int)
    parser.add_argument("--hz", choices=(50, 60), type=int, default=60)
    args = parser.parse_args()
    print(convert(**vars(args)), "controller polls")
