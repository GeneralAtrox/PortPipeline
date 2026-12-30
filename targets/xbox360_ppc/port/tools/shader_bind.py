"""Derive the vertex shader containers a game makes at run time by binding a vertex declaration, from the ones on its disc.

XGraphics' bind copies a disc container, sets bit 0x40 of its magic's last byte and writes each vertex fetch from the declaration, in the
declaration's element order (within one run of adjacent slots; a fetch that overwrites the vertex index in r0.x goes last). So
made_key(container | 0x40) names the copy before the game ever makes it. The declaration decides only the fetches' order, format, offset and
selects. The converted HLSL takes format, offset and selects from the live microcode at the draw (runtime/xb_d3d_vtx.h s_from_fetch), so it
depends on the order alone: when every declaration that has the shader's inputs gives one order the text is the same for all of them, and any
of them may stand for the copy. More than one order is refused, not guessed.

The blobs hold the game's microcode: they go in the workspace's shaders folder or an XB_SHADER_EXTRA one, never in git.

Nearest existing: shader_decode.py - pack_blobs collects the containers as the disc holds them; this makes the bound copies of them.
"""
import argparse
import pathlib
import re
import struct

from shader_decode import Unsupported, bits, container_at, fetch_fields, find_containers, made_key, walk_program

DECL = re.compile(r"d3d vertex declaration \d+ at [0-9a-f]+: (\d+) elements")
WORDS = {6: 1, 7: 1, 16: 1, 17: 1, 25: 1, 26: 2, 31: 1, 32: 2, 33: 1, 34: 2, 35: 4, 36: 1, 37: 2, 38: 4, 57: 3}   # dwords of a vertex format
ELEMENT = re.compile(r"d3d   element \d+: stream (\d+) offset (\d+) type ([0-9a-f]{8}) usage (\d+) index (\d+)")


def declarations(logs):
    """Every distinct declaration run logs list: ((stream, offset, type, usage | index << 4), ...) in element order."""
    found = {}
    for path in logs:
        want, rows = 0, []
        for line in pathlib.Path(path).read_text(encoding="utf-8", errors="replace").splitlines():
            head, el = DECL.search(line), ELEMENT.search(line)
            if head:
                want, rows = int(head[1]), []
            elif el and want:
                rows.append((int(el[1]), int(el[2]), int(el[3], 16), int(el[4]) | int(el[5]) << 4))
                if len(rows) == want:
                    found[tuple(rows)] = want = 0
    return list(found)


def inputs(blob):
    """[(slot, usage)] of the container's vertex input records (the table shader_cuse.xg_fetch_semantics reads), or [] when it has none."""
    size, = struct.unpack_from(">I", blob, 4)
    start, = struct.unpack_from(">I", blob, 24)
    if blob[:3] != b"\x10\x2a\x11" or not blob[3] & 1 or not start or start + 36 > size:
        return []
    skip, count = struct.unpack_from(">II", blob, start + 24)
    at = start + 4 * (skip + 9)
    if not count or at + 4 * count > size:
        return []
    return [(w & 0xFFF, (w >> 12) & 0xFF) for w in struct.unpack_from(">%dI" % count, blob, at)]


def takes_index(x):
    f = fetch_fields(x)
    return f["dst"] == 0 and f["dst_swz"] & 7 != 7


def bind(blob, decl):
    """The bound copy of a disc vertex container, or None when the declaration lacks an input. Stride and prefetch count stay 0: the game sets
    them from the stream, and neither the key nor the HLSL reads them."""
    c = container_at(blob, 0, 0)
    slots = []
    steps, _ = walk_program(c["ucode"], slots)
    words = {s: x for (kind, x, _), s in zip(steps, slots) if kind == "fetch" and not x[0] & 31}
    usage = dict(inputs(blob))
    if not words or set(words) != set(usage) or len(set(usage.values())) != len(usage):
        raise Unsupported("vertex fetches do not match the input records one to one")
    place = {el[3]: i for i, el in enumerate(decl)}
    if not set(usage.values()) <= set(place):
        return None
    out = bytearray(blob)
    out[3] |= 0x40
    base = c["ucode_addr"]
    runs, last = [], None
    for slot in sorted(words):
        if last is None or slot != last + 1:
            runs.append([])
        runs[-1].append(slot)
        last = slot
    for run in runs:
        stream = reach = None
        for slot, source in zip(run, sorted(run, key=lambda s: (takes_index(words[s]), place[usage[s]]))):
            x, el = words[source], decl[place[usage[source]]]
            f = fetch_fields(x)
            fetch = 95 - el[0]
            w0 = (x[0] & ~(0x7F << 20)) | (fetch // 3) << 20 | (fetch % 3) << 25
            swz = 0
            for lane in range(4):
                sel = bits(f["dst_swz"], 3 * lane, 3)
                swz |= (bits(el[2], 10 + 3 * sel, 3) if sel < 4 else sel) << (3 * lane)
            if el[2] & 63 not in WORDS:
                raise Unsupported("vertex format %d" % (el[2] & 63))
            at = el[1] // 4
            mini = el[0] == stream and at + WORDS[el[2] & 63] <= reach   # a mini fetch reuses the full one's 8 dwords
            if not mini:
                stream, reach = el[0], at + 8
            w1 = (x[1] & 0xBFC0C000) | swz | bits(el[2], 8, 2) << 12 | (el[2] & 63) << 16 | mini << 30
            struct.pack_into(">III", out, base + 12 * slot, w0, w1, (x[2] & 0x80000000) | at << 8)
    return bytes(out)


def order(blob):
    """What the HLSL takes from the fetches: each one's slot, destination register and written lanes."""
    c = container_at(blob, 0, 0)
    slots = []
    steps, _ = walk_program(c["ucode"], slots)
    f = [(s, fetch_fields(x)) for (kind, x, _), s in zip(steps, slots) if kind == "fetch" and not x[0] & 31]
    return tuple((s, x["dst"], tuple(bits(x["dst_swz"], 3 * i, 3) != 7 for i in range(4))) for s, x in f)


def bound(blob, decls):
    """The one bound copy every fitting declaration agrees on. Raises Unsupported when none fits or they disagree."""
    copies = [b for b in (bind(blob, d) for d in decls) if b]
    ways = {order(b) for b in copies}
    if len(ways) != 1:
        raise Unsupported("%d fetch orders over %d fitting declarations" % (len(ways), len(copies)))
    return copies[0]


def sources(paths):
    """{key: the distinct blobs under it} of every container in the given files. A vertex key leaves the microcode out, so two can share one."""
    out = {}
    for p in paths:
        data = pathlib.Path(p).read_bytes()
        for c in find_containers(data, 0):
            size, x = struct.unpack_from(">II", data, c["addr"] + 4)
            blob = data[c["addr"]:c["addr"] + size + x]
            out.setdefault(made_key(blob), set()).add(blob)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--source", nargs="+", required=True, help="files holding the disc's containers (the image, the shader packs)")
    ap.add_argument("--log", nargs="+", required=True, help="run logs that list the game's vertex declarations")
    ap.add_argument("--have", required=True, help="the workspace's folder of <key>.bin: copies already there are left alone")
    ap.add_argument("--out", required=True, help="folder for the derived <key>.bin")
    ap.add_argument("--only", nargs="*", help="keys to derive (default: every one missing)")
    a = ap.parse_args()
    decls, made, why = declarations(a.log), 0, {}
    have = {p.stem.lower() for p in pathlib.Path(a.have).glob("*.bin")}
    out = pathlib.Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    for blobs in sources(a.source).values():
        blob = min(blobs)
        if not blob[3] & 1 or blob[3] & 0x40:
            continue
        key = "%08x" % made_key(blob[:3] + bytes([blob[3] | 0x40]) + blob[4:])
        if key in have or (a.only and key not in a.only):
            continue
        try:
            if len(blobs) > 1:
                raise Unsupported("two disc shaders share the key")
            copy = bound(blob, decls)
        except Unsupported as e:
            why.setdefault(re.sub(r"\d+ fitting", "the fitting", str(e)), []).append(key)
            continue
        (out / (key + ".bin")).write_bytes(copy)
        made += 1
    print("%d declarations, %d copies derived, %d refused" % (len(decls), made, sum(map(len, why.values()))))
    for reason, keys in sorted(why.items()):
        print("  %s: %s" % (reason, " ".join(sorted(keys))))


if __name__ == "__main__":
    main()
