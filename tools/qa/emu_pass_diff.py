"""Compare per-vblank render-pass inventories and displayed RGB without rescaling.

Nearest existing: ref_compare.py ranks a single capture against a final error mask.
"""
import json
import re


def pick(row, *keys, default=None):
    return next((row[key] for key in keys if row.get(key) is not None), default)


def role(row):
    value = pick(row, "list_type", "role", "name", "kind", "type", default="")
    name = re.sub("[^a-z0-9]", "", str(value).lower())
    return {"draws": "", "draw": "", "pass": "", "composite": "present",
            "modifier": "modvol", "modifiervolumes": "modvol", "modifiervolume": "modvol",
            "punchthrough": "punch_through", "punch": "punch_through",
            "bgclear": "bg_clear", "clear": "bg_clear", "trans": "translucent"}.get(name, name)


def inventory(root):
    folder = root / "passes" if (root / "passes").is_dir() else root
    frames = {}
    for path in sorted(folder.rglob("passes.json")):
        doc = json.loads(path.read_text(encoding="utf-8-sig"))
        match = re.fullmatch(r"(?:frame|vblank|vb)_?(\d+)", path.parent.name)
        vb = int(pick(doc, "requested_frame_vblank", "vblank", "frame", "end_vblank",
                      default=match[1] if match else 1))
        if vb in frames or vb <= 0 or doc.get("complete", True) is not True:
            raise ValueError(f"{path}: duplicate or incomplete pass frame")
        entries = frames[vb] = {}
        for pos, row in enumerate(doc["passes"]):
            i = int(pick(row, "index", "pass_idx", "pass_id", "pass_index", default=pos))
            if i < 0 or i in entries:
                raise ValueError(f"{path}: duplicate or negative pass {i}")
            name = pick(row, "file", "png_path", "png", "pass_png", default=f"pass_{i:02}.png")
            png = path.parent / name
            if not png.exists() and (root / name).exists():
                png = root / name
            if not png.resolve().is_relative_to(root.resolve()):
                raise ValueError(f"{path}: pass image outside bundle")
            target = pick(row, "render_target", "target", default={})
            target = target if isinstance(target, dict) else {}
            draws = pick(row, "draws_in_pass", "draw_count")
            if draws is None and "draw_end" in row and "draw_start" in row:
                draws = int(row["draw_end"]) - int(row["draw_start"]) + 1
            entries[i] = dict(index=i, role=role(row), png=png, draws=draws,
                              fmt=pick(target, "fmt", "format", default=pick(row, "fmt", "format")),
                              changed_pixels=row.get("changed_pixels"))
    if not frames:
        raise ValueError(f"{root}: no passes.json")
    return frames


def pairs(left, right):
    """Reserve named matches first so a missing list cannot shift later named passes."""
    remaining = dict(sorted(right.items()))
    matched = {}
    for i, a in sorted(left.items()):
        if a["role"]:
            j = next((j for j, b in remaining.items() if b["role"] == a["role"]), None)
            if j is not None:
                matched[i] = remaining.pop(j)
    for i, a in sorted(left.items()):
        b = matched.get(i)
        if b is None and i in remaining and not (a["role"] and remaining[i]["role"]):
            b = remaining.pop(i)
        yield a, b
    for b in remaining.values():
        yield None, b


def rgb_delta(ref, native):
    """Absolute RGB error shared by the pass metrics and coverage heatmaps."""
    import numpy as np
    return np.abs(np.subtract(ref, native, dtype=np.float32))


def image_metrics(a, b, pixels):
    import numpy as np
    from gfx_oracle import ssim, worst_tile
    (size, x), (other, y) = pixels(a), pixels(b)
    if size != other:
        return dict(reference_size=size, native_size=other)
    w, h = size
    if x == y:
        return dict(differing_pixels=0, max_channel_delta=0, bbox=None, worst_tile_rms=0, ssim=1,
                    mae=0, pixels_gt8=0)
    ref, native = (np.frombuffer(data, np.uint8).reshape(h, w, 3) for data in (x, y))
    delta = rgb_delta(ref, native)
    ys, xs = np.nonzero(np.any(delta, axis=2))
    rms, tile = worst_tile(np.sqrt(np.mean(delta**2, axis=2)))
    luma = np.array([.299, .587, .114])
    return dict(differing_pixels=len(xs), max_channel_delta=int(delta.max()), mae=float(delta.mean()),
                pixels_gt8=int(np.count_nonzero(delta.max(axis=2) > 8)),
                bbox=[int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1],
                worst_tile_xy=tile[:2], worst_tile_rms=rms,
                ssim=ssim(ref @ luma, native @ luma))


def compare_passes(roots, note, report, pixels):
    left, right = map(inventory, roots)
    results = report["passes"] = []
    for vb in sorted(left.keys() | right.keys()):
        a, b = left.get(vb, {}), right.get(vb, {})
        if vb not in left or vb not in right:
            note(vb, "pass_frame", missing="native" if vb in left else "reference")
        if len(a) != len(b):
            note(vb, "pass_count", reference=len(a), native=len(b))
        for ref, port in pairs(a, b):
            row = dict(pass_id=(ref or port)["index"], role=(ref or {}).get("role") or
                       (port or {}).get("role") or None)
            for side, entry in (("reference", ref), ("native", port)):
                row[side] = {k: v for k, v in entry.items() if k != "png"} if entry else None
            if not ref or not port:
                row["missing"] = "native" if ref else "reference"
            else:
                fields = [key for key in ("index", "changed_pixels", "draws", "fmt")
                          if ref[key] is not None and port[key] is not None and ref[key] != port[key]]
                if fields:
                    row["fields"] = fields
                if not ref["png"].is_file() or not port["png"].is_file():
                    row["missing_png"] = [k for k, p in (("reference", ref), ("native", port))
                                          if not p["png"].is_file()]
                else:
                    row.update(image_metrics(ref["png"], port["png"], pixels))
            row["parity"] = not row.get("fields") and row.get("differing_pixels") == 0
            results.append(dict(vblank=vb, **row))
            if not row["parity"]:
                note(vb, "pass", **row)
    if not results:
        raise ValueError("both pass inventories are empty")
