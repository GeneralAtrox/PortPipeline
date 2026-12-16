"""Compare two phangrade.emu_export.v1 scenes without assuming identical clocks.
Nearest existing: emu_parity_diff.py - lockstep equality cannot compare differently batched draws.

--port-vblank and --emu-vblank use bundle-local numbers. Select one rendered
frame from each export. Raw texture hashes remain visible even when both sides
provide canonical decoded RGBA hashes. Missing evidence is never a perfect score.
"""
import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
from statistics import median
import struct
import sys

import numpy as np
from PIL import Image

ROLES = {0: "opaque", 2: "translucent", 4: "punch_through"}
FORMATS = "ARGB1555 RGB565 ARGB4444 YUV422 BUMP PAL4 PAL8 RESERVED".split()


def metadata(folder):
    m = json.loads((folder / "meta.json").read_text(encoding="utf-8-sig"))
    if m["schema"] != "phangrade.emu_export.v1" or not m["complete"] or m.get("dropped_events"):
        raise ValueError(f"incomplete or invalid export: {folder}")
    return m


def frame(folder, vb):
    for prefix in ("frame", "vblank"):
        path = folder / "frames" / f"{prefix}_{vb:06}.png"
        if path.is_file():
            return path
    raise ValueError(f"missing image at {folder} VB {vb}")


def draws(folder, vb):
    with (folder / "draws.jsonl").open(encoding="utf-8-sig") as src:
        for line in src:
            r = json.loads(line)
            if r["vblank"] > vb:
                break
            if r["vblank"] == vb and r["k"] == "draw":
                yield r


def pvr_vertices(file, row):
    """Expand Flycast PGEOM001 strips with the same winding as ta_batch.c."""
    g = row["geom_ref"]
    file.seek(g["offset"])
    h = struct.unpack("<IIIHHIIIIHHIII", file.read(48))
    n = row["vtx_count"]
    if (h[:3] != (0x57524450, row["vblank"], row["n"]) or h[8:10] != (n, 8)
            or h[6] or h[7] or h[10] or h[11] or g["bytes"] != 48 + 4*h[5] + 32*n):
        raise ValueError("invalid PVR geometry reference")
    file.seek(4*h[5], 1)
    v = np.frombuffer(file.read(32*n), "<f4").reshape(n, 8)
    if row["prim"] != "triangle_strip":
        return v, v
    tri = np.arange(max(n-2, 0))[:, None] + np.arange(3)
    tri[1::2, :2] = tri[1::2, 1::-1].copy()
    a, b, c = v[tri, :2].transpose(1, 0, 2)
    u, w = b-a, c-a
    area = u[:, 0]*w[:, 1] - u[:, 1]*w[:, 0]
    if row["cull"] == "back":
        tri = tri[~(area < 0)]
    if row["cull"] == "front":
        tri = tri[~(area > 0)]
    return v, v[tri.ravel()]


def anomalies(r, geometry):
    pos, uv = r.get("pos_nan_inf"), r.get("uv_nan_inf")
    raw = r.get("nan_inf")
    words = Counter()
    if geometry is not None:
        src, emitted = geometry
        pos = int((~np.isfinite(emitted[:, :3])).any(axis=1).sum())
        uv = 0
        if r["ext"]["pcw"] & 8:  # Untextured sprites leave UV slots undefined.
            uv = int((~np.isfinite(emitted[:, 4:6])).any(axis=1).sum())
            for u, v in src[~np.isfinite(src[:, 4:6]).all(axis=1), 4:6].view("<u4"):
                words[f"0x{int(u)>>16:04x}{int(v)>>16:04x}"] += 1
    if any(value is not None and (not isinstance(value, int) or value < 0) for value in (raw, pos, uv)):
        raise ValueError("invalid non-finite count")
    if raw and raw > (pos or 0)+(uv or 0) and (pos is None or uv is None):
        return raw, None, None, words
    if pos is None and uv is None:
        return raw, None, None, words
    return (pos or 0) + (uv or 0), pos, uv, words


def role(r):
    key = r.get("pass_role", r.get("pass_id", "unknown"))
    return ROLES.get(key, {"world_opaque": "opaque", "world_trans": "translucent",
                           "ortho_hud": "hud"}.get(key, str(key)))


def blend(r):
    b = r.get("blend", r.get("blend_mode", "unknown"))
    if not isinstance(b, dict):
        return str(b)
    return "/".join(b.get(k, "?") for k in ("src_rgb", "dst_rgb", "op_rgb")) if b.get("enable") else "off"


def hud(r, dc):
    if role(r) == "hud" or r.get("is_hud") or r.get("rig", {}).get("ortho") or r.get("ortho") or r.get("projection") == "ortho":
        return True
    # Legacy PVR exports have no HUD bit. Treat unculled, textured overlay
    # quads as candidates, retaining their original list membership as well.
    return (dc and role(r) == "translucent" and r.get("cull") == "none" and r.get("textures")
            and (r["vtx_count"] == 4 or r["vtx_count"] % 6 == 0)
            and blend(r).startswith("src_alpha/"))


def zones(r):
    if not r.get("bbox_px"):
        return set()
    x, y, x1, y1 = r["bbox_px"]
    target = r.get("target", {})
    w, h = target.get("w", 640), target.get("h", 480)
    if (x1-x)*(y1-y) > .5*w*h:
        return set()
    return {a+b for i, a in enumerate(("top", "bottom")) for j, b in enumerate(("_left", "_right"))
            if max(x, j*.67*w) < min(x1, (.33+j*.67)*w)
            and max(y, i*.67*h) < min(y1, (.33+i*.67)*h)}


def material(r, dc):
    if dc:
        fmt = [t.get("fmt", "?") for t in r.get("textures", [])]
        fmt = [FORMATS[int(f[4:])] if f.startswith("pvr_") else f for f in fmt]
        # Shared subset: native exports omit the raw ISP/TSP words.
        return str((role(r), r.get("cull"), blend(r), fmt))
    keys = ("vsh_hash", "combiner", "vs_ucode_hash", "ps_ucode_hash", "guest_fmt", "exp_bias", "tev_hash")
    fields = {k: r[k] for k in keys if k in r}
    return json.dumps(fields or r.get("prog_hash"), sort_keys=True)


def signature(folder, vb, meta):
    dc = meta.get("console") in ("dreamcast", "dreamcast_sh4")
    result = dict(vblank=vb, histogram={}, passes=Counter(), materials=Counter(), zones=set(),
                  textures=defaultdict(set), rgba=defaultdict(set), raw_nan_inf=0, nan_inf=0,
                  anomalies=[], rig=defaultdict(list), missing=Counter(), packed_uv=Counter(),
                  world_vertices=Counter(), prim=set(), indexed=False, pos_nan_inf=0, uv_nan_inf=0,
                  normalized_strips=0, pvr_materials=Counter())
    path = folder / "bones_or_verts.bin"
    geom = path.open("rb") if dc and path.exists() else None
    try:
        if geom and geom.read(12) != b"PGEOM001\x01\0\0\0":
            raise ValueError("bad PGEOM001 header")
        for r in draws(folder, vb):
            name, prim, n = role(r), r["prim"], r["vtx_count"]
            if not isinstance(n, int) or n < 0:
                raise ValueError("invalid vertex count")
            geometry = None
            budget = n
            if dc and r.get("geom_ref") and "pvr" in r:
                if not geom:
                    raise ValueError("geometry reference without bones_or_verts.bin")
                geometry = pvr_vertices(geom, r)
                budget = len(geometry[1])
                result["normalized_strips"] += int(prim == "triangle_strip")
            elif dc and "pvr" in r and r.get("nan_inf") and "uv_nan_inf" not in r:
                result["missing"]["PVR geometry"] += 1
            z = r.get("depth", {}).get("write", r.get("depth_write"))
            key = "|".join(map(str, (name, prim, blend(r), z)))
            bucket = result["histogram"].setdefault(key, dict(draws=0, vertices=0))
            bucket["draws"] += 1
            bucket["vertices"] += n
            result["prim"].add(prim)
            result["passes"][name] += n
            result["materials"][material(r, dc)] += 1
            ext = r.get("ext", r)
            if dc and all(k in ext for k in ("isp", "tsp", "tcw")):
                key = str((name, ext["isp"], ext["tsp"], (ext["tcw"] >> 27) & 7))
                result["pvr_materials"][key] += 1
            overlay = hud(r, dc)
            if overlay:
                result["zones"].update(zones(r))
            elif not r.get("particle") and not r.get("is_particle"):
                result["world_vertices"][name] += budget
            for t in r.get("textures", []):
                result["indexed"] |= t.get("fmt") in ("PAL4", "PAL8", "pvr_5", "pvr_6")
                for field, value in (("textures", t.get("sha256")), ("rgba", t.get("tex_rgba_sha256"))):
                    if not value:
                        result["missing"][field] += 1
                        continue
                    for group in {name, "hud" if overlay else "world"}:
                        result[field][group].add(value)
            total, pos, uv, words = anomalies(r, geometry)
            for field, value in (("pos_nan_inf", pos), ("uv_nan_inf", uv)):
                if value is None and total:
                    result[field] = None
                elif result[field] is not None:
                    result[field] += value or 0
            result["raw_nan_inf"] += r.get("nan_inf", 0)
            if total is None:
                result["missing"]["nan_inf"] += 1
            result["nan_inf"] += total or 0
            result["packed_uv"].update(words)
            if total or words:
                result["anomalies"].append(dict(draw=r.get("draw", r.get("n")), owner_pc=r.get("owner_pc"),
                                                nan_inf=total, pos_nan_inf=pos, uv_nan_inf=uv, packed_uv=words))
            rig = r.get("rig", {})
            matrix = rig.get("mat") or {}
            if matrix:
                rig = {**rig, **matrix, "xf_singular": matrix.get("singular"), "xf_nonfinite": matrix.get("nan_inf")}
            if "xmtrx" in rig or "xmtrx" in r:
                matrix = np.array(rig.get("xmtrx", r.get("xmtrx")), dtype=float).reshape(4, 4)
                rig["xf_nonfinite"] = int(not np.isfinite(matrix).all())
                if not rig["xf_nonfinite"]:
                    rig["xf_singular"] = abs(float(np.linalg.det(matrix))) < 1e-8
            for field in ("pack", "hadamard_det_min", "xf_nonfinite", "xf_singular", "cluster_count"):
                if rig.get(field) is not None:
                    result["rig"][field].append(rig[field])
    finally:
        if geom:
            geom.close()
    if not result["passes"].total():
        raise ValueError(f"no draws at {folder} VB {vb}")
    return result


def overlap(p, e):
    return dict(port=len(p), emu=len(e), recall=len(p & e)/len(e) if e else None,
                jaccard=len(p & e)/len(p | e) if p or e else None,
                missing=sorted(e-p), extra=sorted(p-e))


def colors(path):
    with Image.open(path) as image:
        rgb = np.asarray(image.convert("RGB"), dtype=float)
    channels = [rgb @ [0.299, 0.587, 0.114], *rgb.transpose(2, 0, 1)]
    return {name: np.histogram(c, bins=16, range=(0, 256))[0]/c.size
            for name, c in zip(("luma", "red", "green", "blue"), channels)}


def compare(port, emu, mode="anchored", port_vblank=None, emu_vblank=None):
    port, emu = Path(port), Path(emu)
    pm, em = metadata(port), metadata(emu)
    if em.get("snapshot_tier") or em.get("snapshot_base_vblank") or em.get("helper_name") == "PortPipeline":
        raise ValueError("expected a cold-boot helper reference")
    if em.get("cpu_backend") in ("none", "gpupack"):
        raise ValueError("no guest CPU in reference")
    if pm.get("console") != em.get("console"):
        raise ValueError("console mismatch")
    for field in ("game_id", "disc_header_sha256"):
        a, b = (m.get("media", {}).get(field) for m in (pm, em))
        if a and b and a != b:
            raise ValueError(f"{field} mismatch")
    pv, ev = port_vblank or pm["vblanks_captured"][-1], emu_vblank or em["vblanks_captured"][-1]
    p, e = signature(port, pv, pm), signature(emu, ev, em)
    fail, notes = [], []
    delta = p["nan_inf"] - e["nan_inf"]
    if delta > 0:
        fail.append("EXCESS_NAN_INF")
    for field in ("textures", "nan_inf", "PVR geometry"):
        if p["missing"][field] or e["missing"][field]:
            notes.append("missing " + field)
    groups = set(ROLES.values()) | {"world", "hud"} | set(p["passes"]) | set(e["passes"])
    def scores(field):
        return {k: overlap(p[field][k], e[field][k]) for k in sorted(groups)}
    raw = scores("textures")
    canonical = not (p["missing"]["rgba"] or e["missing"]["rgba"]) and bool(
        any(p["rgba"].values()) or any(e["rgba"].values()))
    textures = scores("rgba") if canonical else raw
    if canonical and "missing textures" in notes:
        notes.remove("missing textures")
    if not canonical and (p["indexed"] or e["indexed"]):
        notes.append("indexed source hashes may include different palette data")
    for k, value in textures.items():
        limit = (.95 if k == "hud" else .85) if mode == "anchored" else (.9 if k == "hud" else .75)
        if value["recall"] is not None and value["recall"] < limit:
            fail.append("TEXTURE_RECALL:" + k)
    for name, count in e["passes"].items():
        if count and not p["passes"][name]:
            fail.append("EMPTY_PASS:" + name)
    for name, count in e["world_vertices"].items():
        if p["world_vertices"][name] < .65*count:
            fail.append("VERTEX_DROP:" + name)
    if p["prim"] != e["prim"]:
        notes.append("different primitive batching; histograms are raw, PVR budgets expand available strips")
    elif mode == "anchored":
        for k, b in e["histogram"].items():
            if p["histogram"].get(k, {}).get("draws", 0) < b["draws"]:
                fail.append("DRAW_DROP:" + k)
    if all(s["pvr_materials"].total() == s["materials"].total() for s in (p, e)):
        for side in (p, e):
            side["materials"] = side["pvr_materials"]
    for side in (p, e):
        del side["pvr_materials"]
    missing = e["materials"] - p["materials"]
    recall = 1 - missing.total()/e["materials"].total()
    if mode == "anchored" and p["prim"] == e["prim"] and missing:
        fail.append("MATERIAL_DROP")
    rig = {}
    for k in p["rig"].keys() | e["rig"].keys():
        if not p["rig"][k] or not e["rig"][k]:
            notes.append("unpaired rig metric " + k)
            continue
        aggregate = {"pack": median, "hadamard_det_min": min}.get(k, sum)
        a, b = (aggregate(s["rig"][k]) for s in (p, e))
        rig[k] = dict(port=a, emu=b)
        if (a > b if k.startswith("xf_") else a < b):
            fail.append("RIG:" + k)
    presence = overlap(p["zones"], e["zones"])
    if presence["missing"]:
        fail.append("HUD_ZONE")
    cp, ce = colors(frame(port, pv)), colors(frame(emu, ev))
    distributions = {k: dict(port=cp[k].tolist(), emu=ce[k].tolist(),
                             total_variation=float(abs(cp[k]-ce[k]).sum()/2)) for k in cp}
    if max(v["total_variation"] for v in distributions.values()) > .5:
        fail.append("COLOR_DISTRIBUTION")
    for side in (p, e):
        for key in ("zones", "textures", "rgba", "rig", "prim"):
            del side[key]
    verdict = "FAIL" if fail else "INCONCLUSIVE" if any(n.startswith("missing ") for n in notes) else "PASS"
    def split_delta(key):
        return None if None in (p[key], e[key]) else p[key] - e[key]
    return dict(schema="phangrade.structural_diff.v1", mode=mode, verdict=verdict, failures=fail, notes=notes,
                port=p, emu=e, delta_nan_inf=delta, delta_uv_nan_inf=split_delta("uv_nan_inf"),
                delta_pos_nan_inf=split_delta("pos_nan_inf"), textures=textures, source_hashes=raw,
                texture_key="tex_rgba_sha256" if canonical else "sha256", material_recall=recall,
                missing_materials=missing, rig=rig, hud_zones=presence, color=distributions)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("port", "emu", "out"):
        parser.add_argument("--" + key, type=Path, required=True)
    parser.add_argument("--mode", choices=("anchored", "drifted"), default="anchored")
    parser.add_argument("--port-vblank", type=int)
    parser.add_argument("--emu-vblank", type=int)
    a = parser.parse_args(argv)
    try:
        result = compare(a.port, a.emu, a.mode, a.port_vblank, a.emu_vblank)
        a.out.parent.mkdir(parents=True, exist_ok=True)
        a.out.write_text(json.dumps(result, indent=2, allow_nan=False), encoding="utf-8")
        return {"PASS": 0, "FAIL": 1, "INCONCLUSIVE": 2}[result["verdict"]]
    except (ValueError, OSError, IndexError, KeyError, TypeError, struct.error) as exc:
        print(exc, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
