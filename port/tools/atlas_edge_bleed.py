"""ATLAS_EDGE_BLEED: finds 2D pictures whose neighbours on a texture sheet show along their edge in a finer frame.

A glyph drawn at the console's size samples the middle of its texels. In a finer frame the outer pixels lie nearer the
glyph's edge, where the bilinear filter blends in the texel next to it on the sheet: a hairline beside the glyph. Two
parts, for a Dreamcast GpuPack (gpu_pack_v1, one frame's draw lists and texture memory):

  the draw list   every flat, axis-aligned, bilinear picture cut from a larger texture, and each edge of it whose next
                  texel is visible (alpha) and differs from the edge's own: the edges at risk
  --exe           the renderer itself (pvr_gpu_replay.exe): the flagged draws alone on black, at 1x and at --scale.
                  Along the edges at risk the picture is compared with the same rectangle sampled plainly and sampled no
                  nearer its edge than half a texel. bleed 1.0 is the plain filter's whole leak, 0.0 none. At 1x the
                  picture must be the plain one. --baseline-exe: an earlier build whose 1x frame must be bit-identical.

Exit 0 clean, 1 ATLAS_EDGE_BLEED or a changed 1x frame, 2 bad input. Without --exe the exit code is 0: a risk is a fact of
the art, not a fault of the renderer. The rectangles, limits and samples are worked out here again, not read from
port/base/uv_clamp.h.
Nearest existing: tools/qa/rig_crop_diff.py - compares two screenshots; it cannot tell a neighbour's texel from the art.
"""

import argparse
from collections import defaultdict
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "targets/dreamcast_sh4/tools"), str(ROOT / "port/pvr/tools"), str(ROOT / "port/tools")]
VISIBLE, CONTRAST = 24, 24  # of 255: a neighbour's least alpha, and its least difference from the edge's own texel
SLOP = 1 / 16  # texel
JOIN_REACH = 128


class Picture:
    """One axis-aligned rectangle: box[a] on screen axis a, uv[t] in texels at that axis's low and high edge."""

    def __init__(self, box, uv, along, z):
        self.box, self.uv, self.along, self.z, self.open = box, uv, along, z, set()

    def at(self, t, place):
        (lo, hi), (a, b) = self.box[self.along[t]], self.uv[t]
        return a + (b - a) * (np.asarray(place) - lo) / (hi - lo)


def picture(tris, size):
    """The rectangle two triangles make, or None."""
    p = np.array([v[0] for tri in tris for v in tri], dtype=np.float64)
    if np.ptp(p[:, 2]) or p[:, 3:].min() < -1e-4 or p[:, 3:].max() > 1.0001:
        return None
    lo, hi = p[:, :2].min(0), p[:, :2].max(0)
    if (hi <= lo).any():
        return None
    side = (p[:, :2] - lo) / (hi - lo)
    if (np.minimum(abs(side), abs(side - 1)) > 1 / 1024).any():
        return None
    corner = np.rint(side).astype(int) @ (1, 2)
    first, second = set(corner[:3]), set(corner[3:])
    if len(first) != 3 or len(second) != 3 or first | second != {0, 1, 2, 3} or sum({0, 1, 2, 3} - first | {0, 1, 2, 3} - second) != 3:
        return None
    uv = np.array([p[corner == c, 3:].mean(0) for c in range(4)]) * size
    if any(np.ptp(p[corner == c, 3:] * size, axis=0).max() > SLOP for c in range(4)):
        return None
    along = [0 if abs(uv[0, t] - uv[2, t]) <= SLOP and abs(uv[1, t] - uv[3, t]) <= SLOP else
             1 if abs(uv[0, t] - uv[1, t]) <= SLOP and abs(uv[2, t] - uv[3, t]) <= SLOP else None for t in (0, 1)]
    if None in along:
        return None
    if along[0] == along[1]:  # one coordinate is the same all over: it takes the other axis
        flat = 0 if np.ptp(uv[:, 0]) <= SLOP else 1
        if np.ptp(uv[:, flat]) > SLOP:
            return None
        along[flat] = 1 - along[1 - flat]
    ends = [(uv[0, t], uv[2 if along[t] else 1, t]) for t in (0, 1)]
    if any(abs(b - a) >= size[t] - SLOP for t, (a, b) in enumerate(ends)):
        return None
    return Picture([(lo[0], hi[0]), (lo[1], hi[1])], ends, along, p[0, 2])


def join(a, b):
    """Marks the edges on which one of two pictures carries the other's texture on."""
    if a.along != b.along:
        return
    for t in (0, 1):
        s, o = a.along[t], 1 - t
        p, q, c, d = a.box[s], b.box[s], a.box[1 - s], b.box[1 - s]
        near = min(p[1] - p[0], q[1] - q[0]) / 64
        edge = 1 if abs(p[1] - q[0]) <= near else 0 if abs(p[0] - q[1]) <= near else None
        if edge is None or (a.uv[t][1] > a.uv[t][0]) != (b.uv[t][1] > b.uv[t][0]) or abs(a.uv[t][edge] - b.uv[t][1 - edge]) > .125:
            continue
        if any(abs(b.at(o, c[i]) - a.uv[o][i]) > .125 for i in (0, 1)):
            continue
        slack = min(c[1] - c[0], d[1] - d[0]) / 64
        if d[0] <= c[0] + slack and d[1] >= c[1] - slack:
            a.open.add((t, edge))
        if c[0] <= d[0] + slack and c[1] >= d[1] - slack:
            b.open.add((t, 1 - edge))


def limits(pic, t):
    """The lowest and highest texel coordinate that touches none but the picture's own texels."""
    low = 0 if pic.uv[t][0] <= pic.uv[t][1] else 1
    lo, hi = pic.uv[t][low], pic.uv[t][1 - low]
    a = max(lo, min(lo + .5, np.ceil(lo - .5 - SLOP) + .5))
    b = min(hi, max(hi - .5, np.floor(hi + .5 + SLOP) - .5))
    if a > b:
        a = b = (lo + hi) / 2
    return (-np.inf if (t, low) in pic.open else a), (np.inf if (t, 1 - low) in pic.open else b)


class Draw:
    def __init__(self, list_id, index, state, pictures, texels):
        self.list, self.index, self.pictures, self.texels = list_id, index, pictures, texels
        self.tsp, self.tcw = state[2], state[3]
        self.risks = [(pic, t, e, worst) for pic in pictures for t in (0, 1) for e in (0, 1)
                      if (worst := self.risk(pic, t, e)) >= CONTRAST]

    def row(self, t, line, across):
        size = self.texels.shape[1] if t == 0 else self.texels.shape[0]
        if not 0 <= line < size:
            return None  # the texture's own edge: the address mode's matter
        return self.texels[across, line] if t == 0 else self.texels[line, across]

    def risk(self, pic, t, e):
        """The largest difference between the texel past an edge and the edge's own, as each shows (premultiplied)."""
        if (t, e) in pic.open:
            return 0
        out = 1 if (pic.uv[t][1] > pic.uv[t][0]) == bool(e) else -1
        end = pic.uv[t][e]
        inner = int(np.ceil(end - .5 - SLOP)) if out < 0 else int(np.floor(end + .5 + SLOP)) - 1
        if abs(end - (inner + .5)) <= SLOP:
            return 0  # pulled in by half a texel already
        a, b = sorted(pic.uv[1 - t])
        across = np.arange(int(np.floor(a + SLOP)), max(int(np.ceil(b - SLOP)), int(np.floor(a + SLOP)) + 1))
        inside, outside = self.row(t, inner, across), self.row(t, inner + out, across)
        if inside is None or outside is None:
            return 0
        shown = [np.concatenate((c[:, :3] * c[:, 3:], c[:, 3:]), 1) for c in (inside, outside)]
        return float((abs(shown[0] - shown[1]).max(1) * (outside[:, 3] * 255 >= VISIBLE)).max() * 255)


def mip0(pic, tsp, scale):
    d = (tsp >> 8) & 15
    return all(abs(b - a) * max(1, d / 4) < scale * (hi - lo)
               for t, (a, b) in enumerate(pic.uv) for lo, hi in [pic.box[pic.along[t]]])


def scan(pack, scale=4):
    from dc_raster_ref import fetch
    from dc_ta_ref import PCW_TEXTURE, batches, visible_triangles

    draws, cache = [], {}
    for _, _, lists in pack.passes:
        faces = [(0.,) * 4] * 2
        for list_id in (0, 4, 2):
            for index, (state, _, tris) in enumerate(batches(lists[list_id], list_id, faces)):
                pcw, isp, tsp, tcw = state
                mip = tcw >> 31
                if not pcw & PCW_TEXTURE or not tsp >> 13 & 1:
                    continue
                if mip and ((tsp >> 13 & 3) != 1 or (tcw >> 27 & 7) > 2 or tcw & (1 << 26)):
                    continue
                tris = list(visible_triangles(tris, isp))
                if not mip and any(tri[k][0][2] != tri[0][0][2] for tri in tris for k in (1, 2)):
                    continue  # the world
                w, h = 8 << (tsp >> 3 & 7), 8 << (tsp & 7)
                pictures, i = [], 0
                while i + 1 < len(tris):
                    pic = picture(tris[i:i + 2], (w, h))
                    if pic and mip and any(not 0 <= c <= 1 for tri in tris[i:i + 2] for v in tri for c in v[0][3:]):
                        pic = None
                    pictures += [pic] if pic else []
                    i += 2 if pic else 1
                for a, pic in enumerate(pictures):
                    for other in pictures[a + 1:a + 1 + JOIN_REACH]:
                        join(pic, other)
                if mip:
                    pictures = [pic for pic in pictures if mip0(pic, tsp, scale)]
                if pictures:
                    key = (tcw, w, h)
                    if key not in cache:
                        y, x = np.mgrid[:h, :w]
                        cache[key] = fetch(pack, tcw, x.ravel(), y.ravel(), w, h, 0).reshape(h, w, 4)
                    draws.append(Draw(list_id, index, state, pictures, cache[key]))
    return draws


def sample(texels, u, v):
    h, w = texels.shape[:2]
    u, v = u - .5, v - .5
    x, y = np.floor(u).astype(int), np.floor(v).astype(int)
    fx, fy = (u - x)[..., None], (v - y)[..., None]
    at = lambda i, j: texels[np.clip(j, 0, h - 1), np.clip(i, 0, w - 1)]  # noqa: E731
    return (at(x, y) * (1 - fx) + at(x + 1, y) * fx) * (1 - fy) + (at(x, y + 1) * (1 - fx) + at(x + 1, y + 1) * fx) * fy


def predict(draw, scale):
    """The draw alone on black: sampled plainly, sampled within each picture, and the edge pixels where they differ."""
    plain, within = np.zeros((480 * scale, 640 * scale, 3)), np.zeros((480 * scale, 640 * scale, 3))
    ring = np.zeros(plain.shape[:2], dtype=bool)
    risky = defaultdict(set)
    for pic, t, e, _ in draw.risks:
        risky[id(pic)].add((t, e))
    for pic in draw.pictures:
        spans = [(max(int(np.ceil(lo * scale - .5)), 0), min(int(np.ceil(hi * scale - .5)), n * scale))
                 for (lo, hi), n in zip(pic.box, (640, 480))]
        (x0, x1), (y0, y1) = spans
        if x0 >= x1 or y0 >= y1:
            continue
        y, x = np.mgrid[y0:y1, x0:x1]
        place = ((x + .5) / scale, (y + .5) / scale)
        uv = [pic.at(t, place[pic.along[t]]) for t in (0, 1)]
        part = np.s_[y0:y1, x0:x1]
        for image, coords in ((plain, uv), (within, [np.clip(uv[t], *limits(pic, t)) for t in (0, 1)])):
            c = np.clip(sample(draw.texels, *coords), 0, 1)
            image[part] = c[..., :3] * c[..., 3:] + image[part] * (1 - c[..., 3:])
        near = np.zeros(x.shape, dtype=bool)
        for t, e in risky[id(pic)]:
            near |= abs(uv[t] - pic.uv[t][e]) < .5
        ring[part] = near  # a later picture's inside covers an earlier one's edge
    return plain * 255, within * 255, ring


def isolated(draw, pack, folder):
    """The draw's pictures as white modulated quads in submission order on black, over the pack's texture memory."""
    import dc_ta_packs as packs

    tsp = packs.BLEND | packs.USE_ALPHA | packs.FOG_OFF | (3 << 6) | draw.tsp & 0x7ef3f & ~(1 << 14)
    stream = struct.pack("<8I", (4 << 29) | (2 << 24) | 8 | 2, 7 << 29, tsp, draw.tcw, 0, 0, 0, 0)
    w, h = draw.texels.shape[1], draw.texels.shape[0]
    for pic in draw.pictures:
        for i, (cx, cy) in enumerate(((0, 0), (1, 0), (0, 1), (1, 1))):
            uv = [pic.uv[t][(cx, cy)[pic.along[t]]] for t in (0, 1)]
            stream += struct.pack("<I5f2I", (7 << 29) | ((i == 3) << 28), pic.box[0][cx], pic.box[1][cy], 1.,
                                  uv[0] / w, uv[1] / h, 0xffffffff, 0)
    full = b"".join(struct.pack("<I3f4I", (7 << 29) | ((i == 3) << 28), x, y, .5, 0, 0, 0xff000000, 0)
                    for i, (x, y) in enumerate(((0, 0), (640, 0), (0, 480), (640, 480))))
    black = struct.pack("<8I", (4 << 29) | 2, 7 << 29, packs.FOG_OFF, 0, 0, 0, 0, 0) + full
    packs.write_pack(folder, ((0, (black, b"", stream, b"", b"")),), pack.vram, pack.palette)
    data = bytearray((folder / "stream.bin").read_bytes())
    struct.pack_into("<I", data, 4 * 153, pack.palette_format)
    (folder / "stream.bin").write_bytes(data)


def replay(exe, pack, out, scale):
    from PIL import Image
    env = {k: v for k, v in os.environ.items() if k != "PVR_WRITE_GPUPACK"}
    run = subprocess.run([str(Path(exe).resolve()), "--pack", str(pack), "--out", str(out), "--warp",
                          "--size", f"{640 * scale}x{480 * scale}"], capture_output=True, text=True, timeout=120, env=env)
    if run.returncode:
        raise RuntimeError(f"{exe}: exit {run.returncode}\n{run.stderr[-600:]}")
    return np.asarray(Image.open(out / "final.png").convert("RGB")).astype(np.float64)


def leak(shown, plain, within, ring):
    """How much of the plain filter's leak an image shows along the edges: 1 all of it, 0 none; and the pixels it took."""
    could = plain - within
    could[~ring | (abs(could).max(2) < 4)] = 0
    return float(((shown - within) * could).sum() / max((could * could).sum(), 1e-9)), int((abs(could).max(2) > 0).sum())


def gate(pack, folder, draws, args):
    fails, rows = [], []
    if args.work:
        args.work.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.work) as tmp:
        tmp = Path(tmp)
        if args.baseline_exe:
            a, b = (replay(exe, folder, tmp / name, 1) for exe, name in ((args.exe, "now"), (args.baseline_exe, "before")))
            changed = int((a != b).any(2).sum())
            print(f"1x frame against the baseline: {changed} pixels differ")
            fails += ["1x frame changed"] if changed else []
        for n, draw in enumerate(d for d in draws if d.risks):
            alone = tmp / f"pack{n}"
            isolated(draw, pack, alone)
            native, fine = predict(draw, 1), predict(draw, args.scale)
            once = replay(args.exe, alone, tmp / f"a{n}", 1)
            many = replay(args.exe, alone, tmp / f"b{n}", args.scale)
            ratio, pixels = leak(many, *fine)
            # A minified native quad can legitimately sample a lower mip. Compare to the
            # unmodified renderer in that case, never to a prediction from level zero.
            if draw.tcw >> 31 and not all(mip0(pic, draw.tsp, 1) for pic in draw.pictures):
                before = replay(args.baseline_exe, alone, tmp / f"old{n}", 1) if args.baseline_exe else None
                off = float(abs(once - before).max()) if before is not None else None
            else:
                off = float(abs(once - native[0])[native[2]].max(initial=0))
            bad = pixels and ratio > args.max_bleed
            rows.append(dict(list=draw.list, batch=draw.index, texture=f"0x{(draw.tcw & 0x1fffff) << 3:06x}", bleed=round(ratio, 3),
                             pixels=pixels, native_error=None if off is None else round(off, 2), verdict="ATLAS_EDGE_BLEED" if bad else "clean"))
            print("  list {list} batch {batch} texture {texture}: bleed {bleed} over {pixels} pixels at {0}x, "
                  "1x error {native_error}: {verdict}".format(args.scale, **rows[-1]))
            fails += [rows[-1]["verdict"]] if bad else []
            fails += ["1x is not the plain picture"] if off is not None and off > 3 else []
    return rows, fails


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--pack", type=Path, required=True)
    ap.add_argument("--texture", type=lambda s: int(s, 0) & 0x7fffff, help="only draws of the texture at this address")
    ap.add_argument("--exe", type=Path, help="pvr_gpu_replay.exe to judge")
    ap.add_argument("--baseline-exe", type=Path)
    ap.add_argument("--scale", type=int, default=4)
    ap.add_argument("--max-bleed", type=float, default=.1)
    ap.add_argument("--work", type=Path, help="folder for the temporary packs and pictures")
    ap.add_argument("--json", type=Path)
    args = ap.parse_args()
    import dc_gpu_oracle
    try:
        pack = dc_gpu_oracle.load_pack(args.pack)
        draws = [d for d in scan(pack, args.scale) if args.texture in (None, (d.tcw & 0x1fffff) << 3)]
    except (OSError, ValueError, KeyError) as exc:
        print(f"atlas_edge_bleed: {exc}", file=sys.stderr)
        return 2
    found = []
    for d in draws:
        if d.risks:
            found.append(dict(list=d.list, batch=d.index, texture=f"0x{(d.tcw & 0x1fffff) << 3:06x}", size=list(d.texels.shape[1::-1]),
                              pictures=len(d.pictures), edges=len(d.risks), contrast=round(max(r[3] for r in d.risks))))
            print("at risk: list {list} batch {batch} texture {texture} {size}: {edges} edges of {pictures} pictures, "
                  "contrast up to {contrast}".format(**found[-1]))
    print(f"{len(draws)} flat bilinear draws, {len(found)} with edges at risk")
    try:
        rows, fails = gate(pack, args.pack, draws, args) if args.exe else ([], [])
    except (OSError, RuntimeError, subprocess.TimeoutExpired) as exc:
        print(f"atlas_edge_bleed: {exc}", file=sys.stderr)
        return 2
    if args.json:
        args.json.write_text(json.dumps(dict(at_risk=found, renderer=rows, failures=fails), indent=1) + "\n", encoding="utf-8")
    print("ATLAS_EDGE_BLEED gate: " + ("FAIL " + ", ".join(sorted(set(fails))) if fails else "PASS" if args.exe else "not run (no --exe)"))
    return 1 if fails else 0


if __name__ == "__main__":
    raise SystemExit(main())
