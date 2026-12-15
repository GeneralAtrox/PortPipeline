"""level_vertices.py: the vertex detector of level_census.py (its Stage B): runs of 3D points in a file's bytes.

float32 at all four byte alignments (packed level files do not align their vertex arrays) and strides of 12 to 64
bytes, in either byte order; the N64 16-byte Vtx record; Saturn 16.16 points followed by their polygon records.
Readings of the same bytes compete, and the smoothest, most three-dimensional one keeps them.

Nearest existing: tools/region_diff_assets.py - finds texture chunks and archive slots, never vertex arrays.
"""
import math
import struct

import numpy as np

MIN_RUN = 32
STRIDES = (3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 14, 16)   # float32 vertex strides in words (12..64 bytes)
ORDER = {"xbox": "<", "dc": "<", "x360": ">", "gc": ">"}


def run_bounds(mask):
    """(start, end) of every True run of at least MIN_RUN."""
    edges = np.flatnonzero(np.diff(np.concatenate(([False], mask, [False]))))
    starts, ends = edges[::2], edges[1::2]
    keep = ends - starts >= MIN_RUN
    return zip(starts[keep].tolist(), ends[keep].tolist())


def float_candidates(data, order):
    """(first byte, stride in words, xyz) of every run of plausible world coordinates."""
    for a in range(4):
        n = (len(data) - a) // 4
        if n < MIN_RUN * 3:
            continue
        u = np.frombuffer(data, order + "u4", count=n, offset=a)
        exp = (u >> 23) & 0xFF
        ok = ((exp >= 115) & (exp <= 144)) | ((u & 0x7FFFFFFF) == 0)
        nonzero = ((u & 0x7FFFFFFF) != 0).view(np.uint8)
        same = u[1:] == u[:-1]
        text = np.ones(n, bool)
        for shift in (0, 8, 16, 24):
            text &= (((u >> shift) & 0xFF) - 0x20) < 0x5F
        valid = (ok[:-2] & ok[1:-1] & ok[2:] & (nonzero[:-2] + nonzero[1:-1] + nonzero[2:] >= 2)
                 & ~(same[:-1] & same[1:]) & ~(text[:-2] & text[1:-1] & text[2:]))
        if np.count_nonzero(valid) < MIN_RUN:
            continue
        f = u.view(order + "f4")
        for w in STRIDES:
            for p in range(w):
                for s, e in run_bounds(valid[p::w]):
                    at = p + w * np.arange(s, e)
                    yield a + 4 * (p + w * s), w, np.stack((f[at], f[at + 1], f[at + 2]), axis=1).astype(np.float64)


def n64_candidates(data):
    """Runs of 16-byte Vtx records: s16 xyz, a zero flag, texture coordinates, colour."""
    for a in (0, 8):
        n = (len(data) - a) // 16
        if n < MIN_RUN:
            continue
        r = np.frombuffer(data, ">i2", count=n * 8, offset=a).reshape(n, 8)
        xyz = r[:, :3].astype(np.float64)
        valid = ((r[:, 3] == 0) & (np.abs(xyz) <= 32000).all(1) & ((xyz != 0).sum(1) >= 2)
                 & ~((r[:, 0] == r[:, 1]) & (r[:, 1] == r[:, 2])))
        for s, e in run_bounds(valid):
            yield a + 16 * s, 4, xyz[s:e]


def quads_follow(data, start, verts):
    """SGL polygons after a point list: at least 8 records of four vertex indices below the point count."""
    tail = data[start:start + (64 << 10)]
    for stride, first in ((8, 0), (20, 12)):
        n = (len(tail) - first) // stride
        if n < 8:
            continue
        raw = np.frombuffer(tail[first:first + n * stride], np.uint8).reshape(n, stride)[:, :8]
        q = raw[:, 0::2].astype(np.int32) * 256 + raw[:, 1::2]
        good = (q < verts).all(1) & (q != 0).any(1)
        if np.convolve(good.astype(np.int8), np.ones(8, np.int8), "valid").max() == 8:
            return True
    return False


def polygon_list(data, start, verts):
    """SGL polygons straight after a point list: consecutive records of four indices, at least three of them
    different, that use most of the points. Bitmaps and PCM sound pass quads_follow, but not this."""
    tail = data[start:start + (64 << 10)]
    need = max(8, verts // 4)
    for skip in (0, 4, 8):
        for stride, first in ((8, 0), (20, 12)):
            n = (len(tail) - skip - first) // stride
            if n < need:
                continue
            raw = np.frombuffer(tail, np.uint8, n * stride, skip + first).reshape(n, stride)[:, :8]
            q = raw[:, 0::2].astype(np.int32) * 256 + raw[:, 1::2]
            good = (q < verts).all(1) & ((np.diff(np.sort(q, axis=1), axis=1) != 0).sum(1) >= 2)
            edges = np.flatnonzero(np.diff(np.concatenate(([0], good.view(np.int8), [0]))))
            for s, e in zip(edges[::2], edges[1::2]):
                if e - s >= need and len(np.unique(q[s:e])) >= 0.6 * verts:
                    return True
    return False


def sat_candidates(data):
    n = len(data) // 4
    if n < MIN_RUN * 3:
        return
    v = np.frombuffer(data, ">i4", count=n).astype(np.float64) / 65536
    ok = (v == 0) | ((np.abs(v) >= 0.05) & (np.abs(v) <= 16384))
    nonzero = (v != 0).view(np.uint8)
    valid = ok[:-2] & ok[1:-1] & ok[2:] & (nonzero[:-2] + nonzero[1:-1] + nonzero[2:] >= 2)
    runs = []
    for p in range(3):
        for s, e in run_bounds(valid[p::3]):
            at = p + 3 * np.arange(s, e)
            if quads_follow(data, 4 * (p + 3 * e), e - s):
                runs.append((4 * (p + 3 * s), 3, np.stack((v[at], v[at + 1], v[at + 2]), axis=1)))
    # A model file has several real point and polygon lists; without two, the runs are bitmap or sound bytes.
    if sum(polygon_list(data, first + 12 * len(xyz), len(xyz)) for first, _, xyz in runs) >= 2:
        yield from runs


def xbox_meshes(data):
    """Known Xbox layouts put XYZ first. Generic scanning can pick the normals instead."""
    if data[4:8] == b"MGIc" and data[32:36] == b"VERS" and data[92:96] == b"data":
        count, fmt = struct.unpack_from("<II", data, 60)
        stride = {3: 24, 0x1003: 32, 0x2003: 40}.get(fmt)
        if stride and count and len(data) == 100 + count * stride:
            xyz = np.frombuffer(data, "<f4", offset=100).reshape(count, -1)[:, :3]
            return [(stride, 0, xyz)] if np.isfinite(xyz).all() else []
    if len(data) < 8 or data[:4] not in (b"\x01\x01\0\x80", b"\x02\x01\0\x80"):
        return None
    magic, meshes = struct.unpack_from("<II", data)
    at, runs = 8, []
    for _ in range(meshes):
        if at + 68 > len(data):
            return None
        flags, count, fvf, repeat, tris, batches, nodes = struct.unpack_from("<7I", data, at)
        if flags & 2 or fvf not in (0x152, 0xffffffff) or count != repeat:
            return None
        at += 68 + (12 if tris else 0)  # mesh header, vertex buffer and optional index buffer
        if at + count * 36 > len(data):
            return None
        xyz = np.frombuffer(data, "<f4", count * 9, at).reshape(count, 9)[:, :3]
        if not np.isfinite(xyz).all():
            return []
        if count:
            runs.append((36, at % 4, xyz))
        at += count * 36 + tris * 6 + (batches + nodes) * 92
        if magic == 0x80000102:
            at += (-tris % 4) * 2
    return runs if at == len(data) else None


def vertex_runs(data, console):
    """The coherent, non-overlapping vertex runs of a buffer as (stride in bytes, alignment, xyz)."""
    if console == "xbox":
        meshes = xbox_meshes(data)
        if meshes is not None:
            return meshes
    found = (n64_candidates(data) if console == "n64" else sat_candidates(data) if console == "sat"
             else float_candidates(data, ORDER[console]))
    scored = []
    for first, w, xyz in found:
        spans = np.sort(xyz.max(0) - xyz.min(0))
        diagonal = math.sqrt(float((spans ** 2).sum()))
        step = float(np.median(np.linalg.norm(np.diff(xyz, axis=0), axis=1)))
        if not 0 < step < 0.35 * diagonal:
            continue
        # Best reading of the same bytes: most covered, most evenly three-dimensional, smoothest. Volume would
        # reward readings that pick up bone-index or weight columns beside the positions.
        balance = (float(spans[0] / max(spans[2], 1e-9)) + 0.001) ** (1 / 3)
        scored.append((len(xyz) * w * balance / (step / diagonal + 0.02), first, w, xyz))
    claimed = np.zeros(len(data), bool)
    out = []
    for _, first, w, xyz in sorted(scored, key=lambda c: (-c[0], c[1], c[2])):
        end = first + 4 * w * (len(xyz) - 1) + 12
        if np.count_nonzero(claimed[first:end]) <= (end - first) // 2:
            claimed[first:end] = True
            out.append((4 * w, first % 4, xyz))
    return out


def entropy(data):
    counts = np.bincount(np.frombuffer(data[:4 << 20], np.uint8), minlength=256)
    p = counts[counts > 0] / counts.sum()
    return float(-(p * np.log2(p)).sum())
