"""Xbox 360 scene resources for level_census. Keep container evidence separate from world-scale hits.

Nearest existing: targets/xbox360_ppc/tools/lzx.py decodes individual frames. LZXTDecode uses its
own partition table. level_vertices handles unindexed floats but cannot identify GPU resource types.
"""
import re
import struct
import zlib

import numpy as np

from level_vertices import vertex_runs

PART = 1 << 17
STRIDES = {0x10: 20, 0x12: 24, 0x610: 24, 0x612: 28, 0x710: 40, 0x712: 44}
STATIC_SHAPES = (b"hkpStaticCompoundShape", b"hkpMoppBvTreeShape", b"hkpExtendedMeshShape",
                 b"hkpStorageExtendedMeshShape", b"hkpBvCompressedMeshShape")


def require(ok):
    if not ok:
        raise ValueError("invalid scene container")


def word(data, at):
    return struct.unpack_from(">I", data, at)[0]


def inflate(data, at, size, packed, budget):
    require(0 < size <= budget[0] and 0 < packed <= len(data) - at)
    budget[0] -= size
    decoder = zlib.decompressobj()
    plain = decoder.decompress(memoryview(data)[at:at + packed], size + 1)
    require(len(plain) == size and decoder.eof and not decoder.unused_data)
    return plain


def collision(data):
    """Indexed triangles with a fourth material halfword. Bound XYZ by the mesh's own AABB."""
    end = 0
    for m in re.finditer(b"\x04\0\0\x04\0\0\0\x0c\0\0\0\0", data):
        p = m.start()
        if p < 4:
            continue
        start = word(data, p - 4)
        faces, count, tree = struct.unpack_from(">III", data, p + 12)
        if not (count and p + 72 <= faces and end <= faces and faces + 8 * count == tree <= start <= len(data)):
            continue
        indices = np.frombuffer(data, ">u2", count * 4, faces).reshape(-1, 4)[:, :3]
        n = int(indices.max()) + 1
        end = start + n * 16
        require(end <= len(data))
        xyz = np.frombuffer(data, ">f4", n * 4, start).reshape(n, 4)[:, :3]
        lo, hi = np.frombuffer(data, ">f4", 6, p + 24).reshape(2, 3)
        require(np.isfinite(xyz).all() and (xyz >= lo - .001).all() and (xyz <= hi + .001).all())
        yield 16, start % 4, xyz


def inline_data(head):
    """A CAFF whose section table starts with .data, inline in the header."""
    return len(head) >= 128 and head.startswith(b"CAFF") and head[64:72] == b".data\0\0\0"


def data_end(head, cap):
    """Bytes of a CAFF up to the end of its .data stream, when that fits the cap; else 0."""
    if not inline_data(head):
        return 0
    end = word(head, 56) + word(head, 100)
    return end if 0 < end <= cap else 0


def level(data, budget, total):
    """CAFF with inline section descriptors. Collision lives in .data, before the texture stream; data may stop there."""
    require(data[60] == 1 and data[64:72] == b".data\0\0\0")
    at, sections = word(data, 56), data[61]
    require(0 < sections <= 8 and 64 + 40 * sections <= at <= len(data))
    require(at + sum(word(data, 100 + 40 * i) for i in range(sections)) == total and at + word(data, 100) <= len(data))
    raw = inflate(data, at, word(data, 80), word(data, 100), budget)
    table, count = word(data, 52) + 4, word(data, 28)
    require(count and table + count * 14 <= len(raw))
    tags = []
    for index, pos, size, section, _ in struct.iter_unpack(">IIIBB", raw[table:table + count * 14]):
        require(0 < index <= word(data, 24) and 0 < section <= sections)
        require(pos + size <= word(data, 40 + 40 * section))
        if section == 1:
            require(pos + size <= table - 4)
            tags.append((raw[pos:pos + min(size, 16)].split(b"\0")[0], pos, size))
    scene = False
    for tag, pos, size in tags:
        if tag.lower().endswith(b"level"):
            scene = True
        elif scene and tag == b"hits":
            return list(collision(raw[pos:pos + size]))
    return []


def bundle(data, budget):
    """CAFF with a compressed directory. Select environment models by Rare's asset labels (aid_model_*_background_*,
    props excluded); packages share assets, so their number is not a level count."""
    require(data[:4] == b"CAFF" and word(data, 20) == 120 and data[72] == 1)
    at = 120 + word(data, 96)
    raw = inflate(data, 120, word(data, 80), at - 120, budget)
    at += word(data, 116)
    sections = data[73]
    require(0 < sections <= 8 and at + sum(word(raw, i * 33 + 29) for i in range(sections)) == len(data))
    offset = sections * 33 + word(data, 76)
    names, count = word(data, 28), word(data, 32)
    base = offset + 4 + names * 4
    end = base + word(raw, offset)
    table = end + 4
    require(count and table + count * 14 <= len(raw))
    selected = []
    for index, pos, size, section, _ in struct.iter_unpack(">IIIBB", raw[table:table + count * 14]):
        require(0 < index <= names and 0 < section <= sections)
        require(pos + size <= word(raw, 33 * (section - 1) + 9))
        if section == 2:
            start = base + word(raw, offset + 4 * index)
            stop = raw.find(b"\0", start, end)
            require(base <= start < stop)
            label = raw[start:stop].split(b",")[0].lower()
            if label.startswith(b"aid_model_") and b"_background_" in label and b"_props_" not in label:
                selected.append((pos, size))
    if not selected:
        return []
    require(raw[66:77] == b".data\0.gpu\0")
    gpu = inflate(data, at + word(raw, 29), word(raw, 42), word(raw, 62), budget)
    runs, end = [], 0
    for pos, size in sorted(set(selected)):
        require(pos >= end)
        end = pos + size
        # GPU floats are word-aligned. Packed attributes can mimic runs with extreme exponents.
        for stride, align, xyz in vertex_runs(gpu[pos:end], "x360"):
            if not align and np.abs(xyz).max() < 32768:
                runs.append((stride, align, xyz))
    return runs


def is_package(data):
    """A big-endian member table whose first member is a CAFF bundle."""
    if len(data) < 24 or data[:4] != b"\0\0\0\1":
        return False
    count, at = word(data, 4), word(data, 12)
    return 0 < count and 8 + 12 * count <= at and data[at:at + 4] == b"CAFF"


def package(data, budget):
    count = word(data, 4)
    end = 8 + 12 * count
    require(count and end <= len(data))
    runs = []
    for _, at, size in struct.iter_unpack(">III", data[8:end]):
        require(end <= at and 120 <= size <= len(data) - at)
        end = at + size
        runs.extend(bundle(data[at:end], budget))
    return count, runs


def ndxr(data):
    """Big-endian NDXR group and draw tables. Skip split/packed streams of unknown layout."""
    require(data[:4] == b"NDXR" and word(data, 4) <= len(data))
    groups = struct.unpack_from(">H", data, 10)[0]
    meta, indices, vertices = struct.unpack_from(">III", data, 16)
    ib, vb = 48 + meta, 48 + meta + indices
    require(groups * 48 <= meta and vb + vertices <= word(data, 4))
    last = 0
    for i in range(groups):
        count, at = struct.unpack_from(">HI", data, 90 + 48 * i)
        require(at >= 48 + 48 * groups and at + count * 48 <= ib)
        for p in range(at, at + count * 48, 48):
            ix, pos, _, n, fmt = struct.unpack_from(">IIIHH", data, p)
            length = struct.unpack_from(">H", data, p + 32)[0]
            stride = STRIDES.get(fmt)
            if not stride or not n or length < 3:
                continue
            require(ix + length * 2 <= indices and last <= pos and pos + n * stride <= vertices)
            ids = np.frombuffer(data, ">u2", length, ib + ix)
            require(((ids < n) | (ids == 65535)).all())
            xyz = np.ndarray((n, 3), ">f4", data, vb + pos, (stride, 4))
            require(np.isfinite(xyz).all())
            last = pos + n * stride
            yield stride, (vb + pos) % 4, xyz


def partition(data, lzx, start, size, first=False):
    dec = lzx.Decoder(PART)
    end = min(len(data), (start // PART + 1) * PART)
    while len(dec.out) < size:
        n = struct.unpack_from(">H", data, start)[0]
        start += 2
        require(n and start + n <= end)
        dec.feed(data[start:start + n], min(32768, size - len(dec.out)))
        start += n
        if first:
            return dec.out
    require(end - start <= 4 and not any(data[start:end]))
    return dec.translated()


def offsets(data, start, size):
    n = word(data, start)
    require(0 < n <= (len(data) - start - 8) // 4)
    table = struct.unpack_from(f">{n + 1}I", data, start + 4)
    require(8 + 4 * n <= table[0] and table[-1] == size and all(a <= b for a, b in zip(table, table[1:])))
    return table


def stage(data, lzx, cap):
    """LZXTDecode. Independent 128 KiB partitions allow skipping the texture bank."""
    count = (word(data, 12) >> 6) & 1023
    width = 32 if data[13] & 64 else 20
    at = 16 + 4 * ((count * width + 31) // 32)
    require(count == (len(data) + PART - 1) // PART and at < len(data))
    bits = int.from_bytes(data[16:at], "big")
    sizes = [(bits >> ((at - 16) * 8 - width * (i + 1))) & ((1 << width) - 1) for i in range(count)]
    require(min(sizes) and sum(sizes) <= cap)
    header = partition(data, lzx, at, sizes[0], first=True)
    outer = offsets(header, 0, sum(sizes))
    require(len(outer) >= 3)
    base = outer[0]
    parts = offsets(header, base, outer[1] - base)
    require(len(parts) >= 4 and header[base + parts[0]:base + parts[0] + 4] == b"NMD.")
    lo, hi = base + parts[2], base + parts[-1]
    meshes, pos = bytearray(), 0
    for i, size in enumerate(sizes):
        if pos < hi and pos + size > lo:
            plain = partition(data, lzx, i * PART or at, size)
            meshes.extend(plain[max(0, lo - pos):hi - pos])
        pos += size
    runs = []
    for a, b in zip(parts[2:], parts[3:]):
        if a < b:
            runs.extend(ndxr(meshes[a - parts[2]:b - parts[2]]))
    return runs


def skin_only(data):
    """A Havok tagfile that binds a skin and holds no static world collision: a character rig, not a level."""
    return (data.startswith(bytes.fromhex("57e0e05710c0c010")) and b"hkxSkinBinding" in data
            and not any(shape in data for shape in STATIC_SHAPES))


def scan(name, data, records, reader, cap, total=None):
    """Return (runs, indexed). None runs delegates to generic scanning, None status leaves data opaque."""
    budget, count = [cap], 1
    try:
        if inline_data(data):
            kind, runs = "CAFF", level(data, budget, total or len(data))
        elif is_package(data):
            count, runs = package(data, budget)
            kind = "CAFF package"
        elif data.startswith(b"\x0f\xf5\x12\xed\x01\0\0\0"):
            lzx = reader("targets/xbox360_ppc/tools", "lzx")
            try:
                kind, runs = "LZX stage", stage(data, lzx, cap)
            except lzx.LzxError:
                return [], None
        elif skin_only(data):
            return [], False
        else:
            return None, False
    except (ValueError, IndexError, struct.error, zlib.error):
        return [], None
    if records is not None:
        records.append(dict(path=name, format=kind, members=count, vertices=sum(len(v) for _, _, v in runs)))
    return runs, kind != "CAFF package"
