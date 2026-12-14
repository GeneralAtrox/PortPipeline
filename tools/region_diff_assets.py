"""Measure changed assets, compressed content, archive members, texture chunks and audio headers.

Nearest existing: tools/census_diff.py - measures code ranges, with no asset or archive handling.
"""
import re
import struct
from collections import Counter, defaultdict
from pathlib import PurePosixPath

from region_diff_model import byte_delta, delta, digest, part

LIMIT = 64 << 20
AKLZ = b"AKLZ~?Qd=\xcc\xcc\xcd"


def unpack(data, target, ghq=None):
    """Flag groups share literal order. AKLZ uses a zero-filled window, GHQ a backward distance."""
    if target > LIMIT:
        raise ValueError("Decoded asset exceeds inspection limit")
    start = 4096 if ghq is None else 0
    out = bytearray(start)
    stream = iter(data)
    while len(out) < start + target:
        flags = next(stream)
        for bit in range(8):
            if flags & (1 << bit):
                out.append(next(stream))
            else:
                lo, hi = next(stream), next(stream)
                if ghq is None:
                    pos = (lo + ((hi & 240) << 4) + 18) & 4095
                    back = (len(out) - pos) % 4096 or 4096
                    length = (hi & 15) + 3
                else:
                    back = ((hi << 4) | (lo >> 4)) + 1
                    length = (lo & 15) + ghq + 1
                if back > len(out):
                    raise ValueError("Invalid archive back reference")
                src = len(out) - back
                block = out[src:src+length]
                if back < length:
                    block = (block * ((length + back - 1) // back))[:length]
                out.extend(block)
            if len(out) >= start + target:
                break
    return bytes(out[start:start + target])


def decoded(data):
    if data.startswith(AKLZ):
        return unpack(data[16:], struct.unpack_from(">I", data, 12)[0])
    return data


def textures(data):
    found = []
    for m in re.finditer(b"GVRT|PVRT", data):
        off = m.start()
        if off + 16 > len(data):
            continue
        length = struct.unpack_from("<I", data, off + 4)[0]
        fmt = ">HH" if m[0] == b"GVRT" else "<HH"
        w, h = struct.unpack_from(fmt, data, off + 12)
        if 0 < w <= 4096 and 0 < h <= 4096 and 8 < length <= len(data) - off - 8:
            found.append((w * h, digest(data[off:off+8+length])))
    return found


def slots(data, ext):
    result = {}
    if data.startswith(b"AFS\0"):
        count = struct.unpack_from("<I", data, 4)[0]
        for i in range(count):
            off, size = struct.unpack_from("<II", data, 8+i*8)
            if size:
                result[i] = digest(part(data, off, size))
    elif ext == ".ghq":
        first = struct.unpack_from("<I", data)[0]
        if first % 4 != 2 or not 10 <= first <= len(data):
            raise ValueError("Unrecognized slot directory")
        offsets = [v for v, in struct.iter_unpack("<I", data[:first-2])]
        if offsets[-1] != len(data):
            raise ValueError("Incomplete GHQ")
        budget = LIMIT
        for i, off in enumerate(offsets[:-1]):
            if off:
                size, packed, mode = struct.unpack_from("<IIH", data, off)
                budget -= size
                if mode > 2 or budget < 0:
                    raise ValueError("Unsupported GHQ section")
                buf = part(data, off+10, packed)
                payload = unpack(buf, size, mode) if mode else buf
                if len(payload) != size:
                    raise ValueError("GHQ length mismatch")
                result[i] = digest(payload)
    return result


def inspect(left, right, ext):
    result = {}
    if left.startswith(AKLZ) or right.startswith(AKLZ):
        left, right = decoded(left), decoded(right)
        result["aklz"] = dict(sizes=[len(left), len(right)], **byte_delta(left, right))
    if ext == ".ghq" or (left.startswith(b"AFS\0") and right.startswith(b"AFS\0")):
        a, b = slots(left, ext), slots(right, ext)
        result["archive"] = dict(slots=[len(a), len(b)],
                                 changed=sorted(k for k in a.keys() | b.keys() if a.get(k) != b.get(k)))
    if ext == ".dsp" and min(len(left), len(right)) >= 96:
        a, b = (struct.unpack_from(">III", buf) for buf in (left, right))
        if all(4000 <= r <= 192000 for r in (a[2], b[2])):
            result["dsp"] = dict(hz=[a[2], b[2]], samples=[a[0], b[0]])
    if ext in {".txt", ".ini", ".csv"}:
        a, b = left.splitlines(), right.splitlines()
        result["text"] = dict(lines=[len(a), len(b)], changed=sum(x != y for x, y in zip(a, b))
                              + abs(len(a)-len(b)))
    a, b = textures(left), textures(right)
    if a or b:
        result["textures"] = dict(chunks=[len(a), len(b)], pixels=[sum(w for w, _ in t) for t in (a, b)],
                                  shared=sum((Counter(a) & Counter(b)).values()))
    return result


def changed(a, b, name, other, ext, sizes):
    x, y = a.readers[name], b.readers[other]
    if max(sizes) > LIMIT:
        return delta(x, y, *sizes)
    left, right = x(0, sizes[0]), y(0, sizes[1])
    record = byte_delta(left, right)
    try:
        record.update(inspect(left, right, ext))
    except (ValueError, StopIteration, struct.error):
        record["inspection"] = "Invalid or unsupported payload"
    return record


def assets(a, b, cache):
    if not a.filesystem or not b.filesystem:
        return None
    counts = Counter()
    folders, extensions = defaultdict(Counter), defaultdict(Counter)
    entries = {}
    exclusive = [defaultdict(list), defaultdict(list)]
    def unique(files):
        names = defaultdict(list)
        for n in files:
            names[n.casefold()].append(n)
        return {k: v[0] for k, v in names.items() if len(v) == 1}

    first, second = unique(a.files), unique(b.files)
    spelling = {first[k]: second[k] for k in sorted(first.keys() & second.keys()) if first[k] != second[k]}
    for name in sorted(a.files.keys() | (b.files.keys() - set(spelling.values()))):
        other = spelling.get(name, name)
        x, y = a.files.get(name), b.files.get(other)
        sizes = [v["size"] if v else 0 for v in (x, y)]
        folder = name.split("/", 1)[0] if "/" in name else "(root)"
        ext = PurePosixPath(name).suffix.lower() or "(none)"
        detail = {}
        if not x or not y:
            side = 0 if x else 1
            status = ("left_only", "right_only")[side]
            if (x or y)["sha256"]:
                exclusive[side][(x or y)["sha256"]].append(name)
        elif not x["sha256"] or not y["sha256"]:
            status = "unreadable"
        elif x["sha256"] == y["sha256"]:
            status = "identical"
        else:
            status = "modified"
            key = (x["sha256"], y["sha256"], ext)
            if key not in cache:
                cache[key] = changed(a, b, name, other, ext, sizes)
            detail = cache[key]
        if status != "identical":
            entries[name] = dict(status=status, sizes=sizes, **detail)
        for group in counts, folders[folder], extensions[ext]:
            group[status] += 1
            group["left_bytes"] += sizes[0]
            group["right_bytes"] += sizes[1]
            if status == "modified":
                group["resized" if sizes[0] != sizes[1] else "same_size"] += 1
                group["differing_bytes"] += detail["differing_bytes"]
    moves = []
    for key in sorted(exclusive[0].keys() & exclusive[1].keys()):
        moves.extend(zip(exclusive[0][key], exclusive[1][key]))
    return dict(counts=counts, folders=dict(folders), extensions=dict(extensions), changes=entries, moves=moves, spelling=spelling)
