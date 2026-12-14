"""Judge PNG/BMP captures (candidate first). Requires Pillow and NumPy.

Nearest existing: frames.py - block SSIM and RGB clusters omit chroma, dark
crush and pillarbox checks. Here SSIM uses one global window. Errors are in
8-bit full-range Y'CbCr units, not Lab delta E. Compare displayed RGB only.

Use --crop X Y W H on both frames, then optionally center-crop each to
--aspect W:H. No scaling, registration or exposure fitting. Pillarbox width
is in the resulting frame. Exit 0 on PASS, 1 on FAIL, 2 on input error.

  --check-wide-seam wide.bmp [--native-aspect 16:9]
  --check-addon-crop on.png off.png [--diff crop.png]

Both checks default to 4:3. Use 16:9 for native HD games. The seam check
expects expanded scenery or a continuous backdrop, so intentional bars can
trigger it. For pixel parity capture the same tick and native pixel density.
Specify the raster ratio for raw dumps (e.g. --native-aspect 320:224).
Only paired checks write a diff on failure. Input errors go to stderr as JSON.
"""
import argparse
import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

TILE = 16
# A one-code RGB perturbation moves each Y, Cb and Cr by at most one.
# Keep mean above sqrt(3), tolerate sparse edge noise at p99, and catch
# even one lost white pixel (RMS 255/16) in an otherwise correct tile.
LIMITS = dict(ssim_min=.99, mean_error=2., p99_error=6., tile_rms=8.,
              brightness_drift=.10, crushed_fraction=.001, border_delta=8)
WIDE_LIMITS = dict(fill_delta=3, solid_fraction=.98, margin_delta=8, spill_fraction=.02,
                   step_delta=8, step_fraction=.75, step_ratio=3)


def native_box(w, h, aspect):
    """Largest centered native rectangle, nearest pixel, right/bottom exclusive."""
    a, b = aspect_ratio(aspect) if isinstance(aspect, str) else aspect
    if min(a, b) <= 0:
        raise ValueError("aspect components must be positive")
    cw, ch = min(w, round(h*a/b)), min(h, round(w*b/a))
    if not cw or not ch:
        raise ValueError("aspect leaves an empty frame")
    x, y = (w-cw)//2, (h-ch)//2
    return x, y, x+cw, y+ch


def load(path, crop, aspect):
    with Image.open(path, formats=["PNG", "BMP"]) as image:
        w, h = image.size
        x = y = 0
        if crop is not None:
            x, y, w, h = crop
            if min(x, y) < 0 or min(w, h) <= 0 or x+w > image.width or y+h > image.height:
                raise ValueError(f"crop outside {path} ({image.width}x{image.height})")
        left, top, right, bottom = native_box(w, h, aspect) if aspect is not None else (0, 0, w, h)
        box = (x+left, y+top, x+right, y+bottom)
        return np.asarray(image.crop(box).convert("RGB")), box


def rgb_distance(a, b):
    return np.abs(np.subtract(a, b, dtype=np.int16)).max(axis=-1)


def perimeter_fill(center):
    # Skip up to three filtered pixels. Inspect all four sides so a single
    # flat sky or floor cannot classify an entire gameplay frame as solid.
    inset = min(3, (min(center.shape[:2])-1)//4)
    inner = center[inset:-inset, inset:-inset] if inset else center
    edges = (inner[0], inner[-1], inner[:, 0], inner[:, -1])
    fill = np.median(np.concatenate(edges), axis=0).astype(np.int16)
    fraction = min(float(np.mean(rgb_distance(edge, fill) <= WIDE_LIMITS["fill_delta"]))
                   for edge in edges)
    return fill, fraction


def boundary_step(lines, boundary):
    """Compare a full-span edge to typical gradients on nearby parallel lines."""
    # A rasterizer may round either way. Exclude the entire filtered
    # transition from the baseline so a spread step cannot mask itself.
    indices = np.arange(max(1, boundary-9), min(len(lines), boundary+10))
    steps = rgb_distance(lines[indices], lines[indices-1])
    strength = np.median(steps, axis=1)
    distance = np.abs(indices-boundary)
    nearby = strength[distance >= 4]
    baseline = float(np.median(nearby)) if nearby.size else 0.
    coverage = (steps > WIDE_LIMITS["step_delta"]).mean(axis=1)
    candidates = np.flatnonzero(distance <= 1)
    full_span = candidates[coverage[candidates] >= WIDE_LIMITS["step_fraction"]]
    pool = full_span if full_span.size else candidates
    peak = max(pool, key=lambda i: (strength[i], -distance[i]))
    spike = full_span.size > 0 and strength[peak] > WIDE_LIMITS["step_ratio"] * baseline
    return dict(boundary=boundary, peak_at=int(indices[peak]), median_step=float(strength[peak]),
                neighbor_step=baseline, span_fraction=float(coverage[peak]), spike=bool(spike))


def check_widescreen_seam(candidate, native_aspect=(4, 3)):
    """Check for exposed margins and sharp vertical or horizontal seams.

    >>> import tempfile
    >>> with tempfile.TemporaryDirectory() as tmp:
    ...     path = Path(tmp) / "frame.bmp"
    ...     frame = Image.new("RGB", (320, 200))
    ...     frame.paste("white", (85, 55, 235, 145))
    ...     frame.save(path)
    ...     check_widescreen_seam(path, (16, 9))["verdict"]
    ...     frame.paste("grey", (0, 0, 320, 10))
    ...     frame.save(path)
    ...     check_widescreen_seam(path, (16, 9))["failed"]
    ...     frame = Image.new("RGB", (384, 240), "grey")
    ...     frame.paste("black", (0, 0, 12, 120))
    ...     frame.save(path)
    ...     check_widescreen_seam(path)["failed"]
    ...     frame.paste("white", (0, 0, 384, 120))
    ...     frame.paste("black", (352, 0, 384, 240))
    ...     frame.save(path)
    ...     check_widescreen_seam(path)["failed"]
    'PASS'
    ['backdrop_bleed', 'boundary_seam']
    ['backdrop_bleed']
    ['boundary_seam']
    """
    frame, _ = load(candidate, None, None)
    h, w = frame.shape[:2]
    box = native_box(w, h, native_aspect)
    left, top, right, bottom = box
    fill, fraction = perimeter_fill(frame[top:bottom, left:right])
    solid = fraction >= WIDE_LIMITS["solid_fraction"]
    sides = {}
    for lines, start, end, low, high in ((frame.swapaxes(0, 1), left, right, "left", "right"),
                                         (frame, top, bottom, "top", "bottom")):
        for name, edge, margin in ((low, start, lines[:start]), (high, end, lines[end:])):
            if not len(margin):
                continue
            step = boundary_step(lines, edge)
            spill = float(np.mean(rgb_distance(margin, fill) > WIDE_LIMITS["margin_delta"]))
            sides[name] = dict(step, mismatch_fraction=spill,
                               bleed=solid and spill > WIDE_LIMITS["spill_fraction"])
    checks = dict(backdrop_bleed=not any(s["bleed"] for s in sides.values()),
                  boundary_seam=not any(s["spike"] for s in sides.values()))
    metrics = dict(perimeter_rgb=fill.tolist(), solid_fraction=fraction, solid=solid, sides=sides)
    return verdict(checks, metrics, WIDE_LIMITS, candidate=str(candidate), candidate_box=box,
                   native_aspect=native_aspect)


def luma(rgb):
    return rgb[..., 0]*.299 + rgb[..., 1]*.587 + rgb[..., 2]*.114


def ssim(x, y):
    """Global luma SSIM with population moments and 8-bit stabilizers."""
    mx, my = x.mean(), y.mean()
    dx, dy = x-mx, y-my
    c1, c2 = (255*.01)**2, (255*.03)**2
    level = (2*mx*my + c1) / (mx*mx + my*my + c1)
    structure = (2*(dx*dy).mean() + c2) / ((dx*dx).mean() + (dy*dy).mean() + c2)
    return float(np.clip(level*structure, -1, 1))


def color_error(candidate, reference, dy):
    # BT.601 full range. Offsets cancel in the difference.
    cb = (np.subtract(candidate[..., 2], reference[..., 2], dtype=float) - dy) / 1.772
    cr = (np.subtract(candidate[..., 0], reference[..., 0], dtype=float) - dy) / 1.402
    return np.sqrt(dy*dy + cb*cb + cr*cr)


def worst_tile(error):
    """Return the hottest tile, including partial tiles at right and bottom."""
    h, w = error.shape
    rows, cols = np.arange(0, h, TILE), np.arange(0, w, TILE)
    sums = np.add.reduceat(np.add.reduceat(error**2, rows, axis=0), cols, axis=1)
    area = np.minimum(TILE, h-rows)[:, None] * np.minimum(TILE, w-cols)
    mse = sums / area
    i, j = np.unravel_index(mse.argmax(), mse.shape)
    x, y = int(cols[j]), int(rows[i])
    return float(np.sqrt(mse[i, j])), [x, y, min(TILE, w-x), min(TILE, h-y)]


def border_spill(candidate, reference, width):
    """Count extra light in nominally black bars, including saturated blue."""
    def count(side):
        ref = reference[:, side].max(axis=2).astype(np.int16)
        gain = candidate[:, side].max(axis=2) - ref
        return int(np.count_nonzero((ref <= LIMITS["border_delta"]) & (gain > LIMITS["border_delta"])))
    return dict(left=count(slice(0, width)), right=count(slice(-width, None)))


def verdict(checks, metrics, limits, **details):
    failed = [key for key, ok in checks.items() if not ok]
    return dict(verdict="FAIL" if failed else "PASS", failed=failed, metrics=metrics,
                checks=checks, limits=limits.copy(), **details)


def measure(candidate, reference, pillarbox_width, exact=False):
    x, y = luma(candidate), luma(reference)
    error = color_error(candidate, reference, x-y)
    tile, region = worst_tile(error)
    mx, my = float(x.mean()), float(y.mean())
    # SSIM alone can rate black vs RGB(1,1,1) below .87. Only excuse it
    # when *every* channel is within one code of the reference.
    delta = np.abs(np.subtract(candidate, reference, dtype=np.int16))
    peak = int(delta.max())
    scores = dict(ssim=ssim(x, y), max_delta=peak, mean_error=float(error.mean()),
                  p99_error=float(np.percentile(error, 99)), tile_rms=tile,
                  worst_tile_xywh=region, candidate_luma=mx, reference_luma=my,
                  brightness_ratio=mx/my if my else None,
                  crushed_fraction=float(np.mean((y >= 16) & (x <= .30*y))))
    checks = {key: scores[key] <= LIMITS[key]
              for key in ("mean_error", "p99_error", "tile_rms", "crushed_fraction")}
    checks["ssim"] = scores["ssim"] >= LIMITS["ssim_min"] or peak <= 1
    # One absolute code of slack also covers black where the ratio is undefined.
    checks["brightness_ratio"] = abs(mx-my) <= max(1.000001, my*LIMITS["brightness_drift"])
    if pillarbox_width:
        spill = border_spill(candidate, reference, pillarbox_width)
        scores["spill_pixels"] = spill
        checks["pillarbox"] = not any(spill.values())
    if exact:
        scores["changed_pixels"] = int(np.count_nonzero(delta.any(axis=-1)))
        checks["center_crop_parity"] = peak == 0
        return verdict(checks, scores, dict(LIMITS, max_delta=0)), error
    return verdict(checks, scores, LIMITS), error


def heatmap(error):
    # More range for small differences, retaining contrast through severe crush.
    levels = [0, 4, 16, 64, 128, 255]
    colors = [(0, 0, 0), (60, 10, 90), (180, 20, 70),
              (255, 90, 10), (255, 210, 35), (255, 255, 255)]
    heat = np.empty((*error.shape, 3), dtype=np.uint8)
    for i, channel in enumerate(zip(*colors)):
        heat[..., i] = np.interp(error, levels, channel)
    return Image.fromarray(heat)


def sheet(path, candidate, reference, error):
    h, w = error.shape
    stride = max(w, 136) + 8
    out = Image.new("RGB", (3*stride+8, h+38), (24, 28, 35))
    draw = ImageDraw.Draw(out)
    panels = (("Reference", Image.fromarray(reference)), ("Candidate", Image.fromarray(candidate)),
              ("Amplified YCbCr error", heatmap(error)))
    for i, (label, panel) in enumerate(panels):
        left = 8 + i*stride
        draw.text((left, 8), label, fill="white")
        out.paste(panel, (left, 30))
    if w >= 400:
        # Legend in the heatmap header, outside the comparison pixels.
        for i, level in enumerate((0, 4, 16, 64, 128, 255)):
            left = 2*stride + w - 240 + 40*i
            out.paste(heatmap(np.full((12, 12), level)), (left, 9))
            draw.text((left+14, 8), str(level), fill="white")
    path.parent.mkdir(parents=True, exist_ok=True)
    out.save(path, format="PNG")


def compare(candidate, reference, *, crop=None, aspect=None, pillarbox_width=0, diff=None, exact=False):
    """Return a JSON-ready verdict. On failure also write the three-panel PNG."""
    candidate, reference = Path(candidate), Path(reference)
    a, abox = load(candidate, crop, aspect)
    b, bbox = load(reference, crop, aspect)
    if a.shape != b.shape:
        raise ValueError(f"framed sizes differ: {a.shape[1]}x{a.shape[0]} vs {b.shape[1]}x{b.shape[0]}")
    if pillarbox_width < 0 or 2*pillarbox_width >= a.shape[1]:
        raise ValueError("pillarbox width must be nonnegative and leave a visible center")
    result, error = measure(a, b, pillarbox_width, exact)
    result.update(candidate=str(candidate), reference=str(reference),
                  candidate_box=abox, reference_box=bbox, pillarbox_width=pillarbox_width, diff=None)
    if result["failed"]:
        path = Path(diff) if diff is not None else candidate.with_suffix(".diff.png")
        if path.exists() and (path.samefile(candidate) or path.samefile(reference)):
            raise ValueError("diff would overwrite an input")
        sheet(path, a, b, error)
        result["diff"] = str(path)
    return result


def check_addon_center_crop(candidate, reference, native_aspect=(4, 3), *, diff=None):
    """Compare the native area of an add-ons-on capture with retail, RGB-exact.

    >>> import tempfile
    >>> with tempfile.TemporaryDirectory() as tmp:
    ...     on, off = Path(tmp) / "on.png", Path(tmp) / "off.png"
    ...     frame = Image.new("RGB", (160, 90), "red")
    ...     frame.paste("black", (20, 0, 140, 90))
    ...     frame.save(on)
    ...     Image.new("RGB", (120, 90)).save(off)
    ...     check_addon_center_crop(on, off)["verdict"]
    ...     frame.putpixel((139, 89), (0, 0, 1))
    ...     frame.save(on)
    ...     check_addon_center_crop(on, off)["failed"]
    'PASS'
    ['center_crop_parity']
    """
    result = compare(candidate, reference, aspect=native_aspect, diff=diff, exact=True)
    result["native_aspect"] = native_aspect
    return result


def aspect_ratio(value):
    parts = value.split(":")
    if len(parts) != 2:
        raise argparse.ArgumentTypeError("expected W:H")
    return tuple(map(int, parts))


class OracleParser(argparse.ArgumentParser):
    def error(self, message):
        self.exit(2, json.dumps(dict(verdict="ERROR", error=message)) + "\n")


def main():
    ap = OracleParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    modes = ap.add_mutually_exclusive_group()
    modes.add_argument("--check-wide-seam", action="store_true", help="inspect one expanded frame")
    modes.add_argument("--check-addon-crop", action="store_true", help="require exact native RGB parity")
    ap.add_argument("candidate", type=Path)
    ap.add_argument("reference", type=Path, nargs="?")
    ap.add_argument("--crop", nargs=4, type=int, metavar=("X", "Y", "W", "H"))
    ap.add_argument("--aspect", "--native-aspect", type=aspect_ratio, metavar="W:H")
    ap.add_argument("--pillarbox-width", type=int, default=0, help="black pixels per side to check for spill")
    ap.add_argument("--diff", type=Path, help="failure sheet (default candidate.diff.png)")
    args = ap.parse_args()
    if (args.check_wide_seam or args.check_addon_crop) and (args.crop or args.pillarbox_width):
        ap.error("--crop and --pillarbox-width are only for ordinary paired comparisons")
    if args.check_wide_seam and (args.reference or args.diff):
        ap.error("--check-wide-seam takes one capture and no --diff")
    if not args.check_wide_seam and not args.reference:
        ap.error("a reference capture is required")
    native = args.aspect or (4, 3)
    try:
        if args.check_wide_seam:
            result = check_widescreen_seam(args.candidate, native)
        elif args.check_addon_crop:
            result = check_addon_center_crop(args.candidate, args.reference, native, diff=args.diff)
        else:
            result = compare(args.candidate, args.reference, crop=args.crop, aspect=args.aspect,
                             pillarbox_width=args.pillarbox_width, diff=args.diff)
    except (ValueError, OSError, OverflowError) as exc:
        ap.error(str(exc))
    print(json.dumps(result, indent=2, allow_nan=False))
    return int(bool(result["failed"]))


if __name__ == "__main__":
    raise SystemExit(main())
