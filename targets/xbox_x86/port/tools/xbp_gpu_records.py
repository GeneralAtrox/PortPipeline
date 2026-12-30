"""Normalize independently evaluated Xbox draw state for gpu_schema.py.

Nearest existing: xbp_d3d_fcap.c, which records the candidate's D3D11 draws.
"""

import hashlib
import struct
import zlib
from pathlib import Path

import numpy as np

from xbp_gpu_raster import BPP, LINEAR, PACKED_YUV

_BLEND = dict(enumerate(("src_color", "inv_src_color", "src_alpha", "inv_src_alpha", "dst_alpha",
                         "inv_dst_alpha", "dst_color", "inv_dst_color", "src_alpha_sat"), 0x300))
_BLEND.update(dict(enumerate(("const_color", "inv_const_color", "const_alpha", "inv_const_alpha"), 0x8001)))
_BLEND.update({0: "zero", 1: "one"})
_ALPHA_EQUIV = {0x300: 0x302, 0x301: 0x303, 0x306: 0x304, 0x307: 0x305, 0x308: 1}
_OPS = {0x8006: "add", 0x800A: "subtract", 0x800B: "rev_subtract", 0x8007: "min", 0x8008: "max"}
_COMPARE = dict(enumerate(("never", "less", "equal", "less_equal", "greater", "not_equal", "greater_equal", "always"), 0x200))
_WRAP = {2: "mirror", 3: "clamp", 4: "border", 5: "clamp"}


def record(rows, record_type, **fields):
    if rows is not None:
        rows.append(dict(n=len(rows), k=record_type, pass_id=0, **fields))


def _blend(simple):
    src, dst, _, op, _, mask = simple[0x11:0x17]
    channels = sum(((mask >> shift) & 1) << i for i, shift in enumerate((16, 8, 0, 24)))
    return dict(enable=bool(simple[1] & 1), src_rgb=_BLEND.get(src, "unknown"), dst_rgb=_BLEND.get(dst, "unknown"),
                src_a=_BLEND.get(_ALPHA_EQUIV.get(src, src), "unknown"), dst_a=_BLEND.get(_ALPHA_EQUIV.get(dst, dst), "unknown"),
                op_rgb=_OPS.get(op, "unknown"), op_a=_OPS.get(op, "unknown"), logic_op="none", write_mask=channels)


def _textures(ref):
    resource = ref.tex[0]
    if not resource or (ref.combiner and ref.combiner[54] & 31 not in (1, 6, 7, 9)):
        return []
    addr, fmt, size = (ref.rd32(resource + offset) for offset in (4, 12, 16))
    code, levels = fmt >> 8 & 255, max(fmt >> 16 & 15, 1)
    if size:
        w, h = (size & 0xFFF) + 1, (size >> 12 & 0xFFF) + 1
    else:
        w, h = 1 << (fmt >> 20 & 15), 1 << (fmt >> 24 & 15)
    if code in (0x0C, 0x0E, 0x0F):
        count = ((w + 3) // 4) * ((h + 3) // 4) * (8 if code == 0x0C else 16)
    elif code in PACKED_YUV:
        count = ((size >> 24) + 1) * 64 * h
    else:
        bpp = BPP.get(LINEAR.get(code, code))
        if bpp is None or (code == 0x0B and not ref.pal[0]):
            return []
        count = ((size >> 24) + 1) * 64 * h if size and code in LINEAR else w * h * bpp
    data = ref.rd(addr, count)
    return [dict(slot=0, fmt=f"nv2a_0x{code:02x}", w=w, h=h, mips=levels,
                 wrap=[_WRAP.get(x, "wrap") for x in ref.tss[0][:2]], filter="linear",
                 sha256=hashlib.sha256(data).hexdigest(), zero=not any(data))]


def _program_hash(ref, textured):
    code = ref.vsh[ref.shader][1] if ref.shader & 1 else None
    vertex = code.tobytes() if code is not None else struct.pack("<I", ref.shader)
    state = struct.pack("<10I", *ref.tss[0][12:20], int(textured), ref.tfactor)
    value = 0xCBF29CE484222325
    for byte in vertex + ref.ps_definition() + state:
        value = ((value ^ byte) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{value:016x}"


def draw(ref, count, sx, sy, sz, iw, uv):
    pre = ref.pretransformed()
    viewport = [0, 0, ref.w, ref.h, 0, 1] if pre else [float(f"{v:g}") for v in ref.vp]
    valid = np.isfinite(sx) & np.isfinite(sy)
    if np.any(iw <= 0):
        x, y, w, h = viewport[:4]
        bounds = (x, y, x + w, y + h)
    elif valid.any():
        bounds = (np.floor(sx[valid].min() + .001), np.floor(sy[valid].min() + .001),
                  np.ceil(sx[valid].max() - .001), np.ceil(sy[valid].max() - .001))
    else:
        bounds = (0, 0, 0, 0)
    box = np.clip(bounds, 0, [ref.w, ref.h, ref.w, ref.h]).astype(int).tolist()
    box[2:] = [max(box[i], box[i + 2]) for i in range(2)]
    textures = _textures(ref)
    simple = ref.simple
    positions = ~np.isfinite(np.column_stack((sx, sy, sz, iw)))
    coords = ~np.isfinite(uv[:, :2])
    bad = int(positions.sum() + coords.sum())
    record(ref.records, "draw", prim="triangles", vtx_count=count, target=dict(w=ref.w, h=ref.h, fmt="x8r8g8b8"),
           viewport=viewport, scissor=[0, 0, ref.w, ref.h], blend=_blend(simple),
           depth=dict(enable=bool(ref.zenable), write=bool(simple[0x17]), func=_COMPARE.get(simple[0x15], "unknown"), bias=0),
           alpha_test=dict(enable=bool(simple[0] & 1), func=_COMPARE.get(simple[0xF], "unknown"), ref=simple[0x10] & 255),
           cull={0x900: "front", 0x901: "back"}.get(ref.cull, "none"), prog_hash=_program_hash(ref, bool(textures)),
           textures=textures, bbox_px=box, nan_inf=bad, pretransformed=pre,
           pos_nan_inf=int(positions.any(axis=1).sum()), uv_nan_inf=int(coords.any(axis=1).sum()))


def present(rows, frame, image):
    if rows is None:
        return
    rgb = image[..., :3]
    h, w = rgb.shape[:2]
    stats = dict(min=round(int(rgb.min()) / 255, 6), max=round(int(rgb.max()) / 255, 6),
                 mean=round(float(rgb.mean()) / 255, 6), pct_zero=round(100 * float(np.mean(~rgb.any(axis=2))), 4),
                 pct_over_1=0, nan_inf=0)
    record(rows, "copy", kind="present", dst_png="pass_000.png", w=w, h=h, stats=stats)
    record(rows, "present", w=w, h=h, frame=frame)


def write_png(path, rgba):
    h, w = rgba.shape[:2]
    raw = b"".join(b"\0" + rgba[y].tobytes() for y in range(h))
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))  # noqa: E731
    Path(path).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", w, h, 8, 6, 0, 0, 0)) +
                           chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def read_png(path):
    """An 8-bit RGBA PNG as (h, w, 4) uint8 (all five row filters)."""
    data, at, idat = Path(path).read_bytes(), 8, b""
    while at < len(data):
        n, kind = struct.unpack(">I4s", data[at:at + 8])
        if kind == b"IHDR":
            w, h = struct.unpack(">2I", data[at + 8:at + 16])
        idat += data[at + 8:at + 8 + n] if kind == b"IDAT" else b""
        at += 12 + n
    raw, out, prev = zlib.decompress(idat), np.zeros((h, w * 4), np.uint8), np.zeros(w * 4, np.int64)
    for y in range(h):
        f, row = raw[y * (w * 4 + 1)], np.frombuffer(raw, np.uint8, w * 4, y * (w * 4 + 1) + 1).astype(np.int64)
        if f == 0:
            cur = row
        elif f == 2:
            cur = (row + prev) & 255
        elif f == 1:
            cur = np.cumsum(row.reshape(w, 4), 0).reshape(-1) & 255
        else:
            cur = np.zeros(w * 4, np.int64)
            for x in range(w * 4):
                a, c, b = (cur[x - 4] if x >= 4 else 0), (prev[x - 4] if x >= 4 else 0), prev[x]
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = (a + b) // 2 if f == 3 else a if pa <= pb and pa <= pc else b if pb <= pc else c
                cur[x] = (row[x] + pred) & 255
        out[y], prev = cur, cur
    return out.reshape(h, w, 4)
