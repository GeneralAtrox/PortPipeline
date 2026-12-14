"""Read proof PNGs and write portable contact sheets without external packages.

Nearest existing: port/tools/texture_pack.py - writes texture PNGs without decoding or tiling proof frames.
"""
import hashlib
import math
import struct
import zlib

SIGNATURE = b"\x89PNG\r\n\x1a\n"
TILE_W, TILE_H, BAND = 324, 268, 26
ALPHABET = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ.-|% "
GLYPHS = (
    "0e11131519110e 040c040404040e 0e11010204081f 1e01010601011e 02060a121f0202 "
    "1f10101e01011e 0608101e11110e 1f010204080808 0e11110e11110e 0e11110f01020c "
    "0e11111f111111 1e11111e11111e 0e11101010110e 1e11111111111e 1f10101e10101f "
    "1f10101e101010 0e11101711110e 1111111f111111 0e04040404040e 0702020212120c "
    "11121418141211 1010101010101f 111b1515111111 11191915131311 0e11111111110e "
    "1e11111e101010 0e11111115120d 1e11111e141211 0f10100e01011e 1f040404040404 "
    "1111111111110e 11111111110a04 11111115151b11 11110a040a1111 11110a04040404 "
    "1f01020408101f 00000000000c0c 0000001f000000 04040404040404 19190204081313 00000000000000"
)
FONT = dict(zip(ALPHABET, (bytes.fromhex(code) for code in GLYPHS.split()), strict=True))


def paeth(a, b, c):
    distances = (abs(b - c), abs(a - c), abs(a + b - c - c))
    return (a, b, c)[distances.index(min(distances))]


def decode(path):
    png = path.read_bytes()
    if not png.startswith(SIGNATURE):
        raise ValueError("invalid PNG signature")
    i, chunks = 8, []
    geometry = None
    while i + 12 <= len(png):
        size, kind = struct.unpack_from(">I4s", png, i)
        end = i + 8 + size
        if end + 4 > len(png) or zlib.crc32(png[i + 4:end]) != struct.unpack_from(">I", png, end)[0]:
            raise ValueError("invalid PNG chunk")
        data = png[i + 8:end]
        if kind == b"IHDR":
            geometry = struct.unpack(">2I5B", data)
        if kind == b"IDAT":
            chunks.append(data)
        if kind == b"IEND":
            break
        i = end + 4
    else:
        raise ValueError("missing PNG end")
    w, h, depth, kind, compression, filters, interlace = geometry
    if not (0 < w * h <= 16_777_216 and depth == 8 and kind in {2, 6} and
            compression == filters == interlace == 0):
        raise ValueError("expected an 8-bit RGB or RGBA non-interlaced PNG")
    step = 4 if kind == 6 else 3
    stride = w * step
    limit = (stride + 1) * h
    inflater = zlib.decompressobj()
    raw = inflater.decompress(b"".join(chunks), limit + 1)
    if len(raw) != limit or not inflater.eof:
        raise ValueError("PNG data size differs from the header")
    prior = bytearray(stride)
    rows = []
    for at in range(0, len(raw), stride + 1):
        mode = raw[at]
        row = bytearray(raw[at + 1:at + 1 + stride])
        if mode > 4:
            raise ValueError("unsupported PNG row filter")
        if mode:
            for j in range(stride):
                left = row[j - step] if j >= step else 0
                up = prior[j]
                extra = (left if mode == 1 else up if mode == 2 else (left + up) // 2 if mode == 3
                         else paeth(left, up, prior[j - step] if j >= step else 0))
                row[j] = (row[j] + extra) & 255
        prior = row
        if step == 4:
            rgb = bytearray(w * 3)
            for c in range(3):
                rgb[c::3] = row[c::4]
            row = rgb
        rows.append(row)
    return w, h, rows


def describe(path):
    w, h, rows = decode(path)
    pixels = b"".join(rows)
    channels = [pixels[c::3] for c in range(3)]
    nonblack = sum(1 for r, g, b in zip(*channels) if max(r, g, b) > 8)
    return {"width": w, "height": h, "pixel_sha256": hashlib.sha256(pixels).hexdigest(),
            "frame_sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
            "not_black_pct": 100 * nonblack / (w * h), "mean_rgb": [sum(c) / (w * h) for c in channels],
            "varying_channels": sum(min(c) != max(c) for c in channels)}


def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


def put_text(rows, x, y, words, max_x, scale=2):
    for char in words.upper():
        if x + 5 * scale >= max_x:
            break
        for j, bits in enumerate(FONT.get(char, FONT[" "])):
            for k in range(5):
                if bits & (16 >> k):
                    pos = 3 * (x + k * scale)
                    for dy in range(scale):
                        rows[y + j * scale + dy][pos:pos + 3 * scale] = b"\xff" * (3 * scale)
        x += 6 * scale


def resample(image, dw, dh):
    """Box-average RGB in each destination cell, including sub-thumbnail sources."""
    w, h, pixels = image
    columns = [(i * w // dw, max(i * w // dw + 1, (i + 1) * w // dw)) for i in range(dw)]
    for j in range(dh):
        lo, hi = j * h // dh, max(j * h // dh + 1, (j + 1) * h // dh)
        source = pixels[lo:hi]
        row = bytearray()
        for a, b in columns:
            count = (b - a) * len(source)
            row.extend(sum(sum(scan[3 * a + c:3 * b + c:3]) for scan in source) // count for c in range(3))
        yield row


def tile(rows, x, y, image):
    w, h, _ = image
    scale = min((TILE_W - 4) / w, (TILE_H - BAND - 2) / h)
    dw, dh = max(1, int(w * scale)), max(1, int(h * scale))
    x += (TILE_W - dw) // 2
    y += BAND + (TILE_H - BAND - dh) // 2
    for j, row in enumerate(resample(image, dw, dh)):
        rows[y + j][3 * x:3 * x + len(row)] = row


def contact_sheet(out, cases):
    count = max(1, len(cases))
    columns = min(count, round(math.sqrt(count * 4 / 3)))
    w, h = columns * TILE_W, math.ceil(count / columns) * TILE_H
    rows = [bytearray(b"\x18\x1c\x22" * w) for _ in range(h)]
    for index, case in enumerate(cases):
        x, y = index % columns * TILE_W, index // columns * TILE_H
        verdict = case["verdict"]
        color = b"\x4c\xb6\x79" if verdict == "PASS" else b"\xd6\x61\x61"
        for j in (y, y + TILE_H - 1):
            rows[j][3 * x:3 * (x + TILE_W)] = color * TILE_W
        for j in range(y, y + TILE_H):
            for edge in (x, x + TILE_W - 1):
                rows[j][3 * edge:3 * edge + 3] = color
        stage = case.get("field")
        if isinstance(stage, list):
            stage = "-".join(map(str, stage))
        label = case["id"]
        if case.get("baseline"):
            label = "BASE-" + label.removeprefix("baseline_")
        title = f"{label} | {verdict}"
        if stage is not None:
            title += f" | {stage}"
        if case.get("proof_png") and not case.get("final_frame", {}).get("pixel_sha256"):
            title += " EARLIER"
        title = title.replace("_", "-")
        if len(title) > 25:
            title = title.replace(" | ", " ")
        if len(title) > 51:
            short = label if len(label) <= 24 else label[:15] + "..." + label[-6:]
            title = f"{short} | {verdict} | {stage}".replace("_", "-")[:51]
        scale = 2 if len(title) <= 25 else 1
        put_text(rows, x + 6, y + (BAND - 7 * scale) // 2, title, x + TILE_W - 2, scale)
        if case.get("proof_png"):
            try:
                tile(rows, x, y, decode(out / case["proof_png"]))
            except (ValueError, OSError, TypeError, struct.error, zlib.error):
                put_text(rows, x + 6, y + 30, "UNREADABLE FRAME", x + TILE_W)
        else:
            put_text(rows, x + 6, y + 30, "NO FRAME", x + TILE_W)
    head = struct.pack(">2I5B", w, h, 8, 2, 0, 0, 0)
    payload = zlib.compress(b"".join(b"\0" + row for row in rows), level=6)
    (out / "contact_sheet.png").write_bytes(SIGNATURE + chunk(b"IHDR", head) + chunk(b"IDAT", payload) + chunk(b"IEND", b""))
