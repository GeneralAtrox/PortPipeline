"""Compare a native port's frame with a stock emulator's frame of the same moment, and say where they differ.

Nearest existing: port/tools/gfx_oracle.py - scores two PNGs globally (SSIM, Y'CbCr error, worst tile); this adds the
8x6 perceptual grid, the upper/lower asymmetry and mirrored-leak signatures that catch a reflection or scissor leak a
global score hides, the Reference | Native | 4x heatmap sheet with the grid drawn on, the culprit-pass ranking against
--dump-passes output, and fetching the reference through ref_backends.py when none is given.

usage:
  py -3.12 tools/qa/ref_compare.py --native frame.png --reference ref.png --out DIR [--passes-json passes/passes.json]
  py -3.12 tools/qa/ref_compare.py --native frame.png --checkpoint route_meta.json --out DIR
  py -3.12 tools/qa/ref_compare.py --native RUN --ref-dir DIR --window 2 --out DIR
  [--ignore-rect x,y,w,h]... [--label 24_bonus4]

Writes DIR/ref_compare.json (phangrade.ref_compare.v1) and DIR/diff_sheet.png; exit 0 PASS or WARN, 1 FAIL, 2 input error.
"""
import argparse
import json
import sys
import re
from bisect import bisect_left, bisect_right
from functools import lru_cache
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "port" / "tools"))
import gfx_oracle  # noqa: E402
sys.path.insert(0, str(HERE.parents[1]))
from tools.qa import ref_backends

CANON = (640, 480)
GRID = (8, 6)


def load(path, size=CANON, crop=True):
    """RGB at the console's canonical size, with pure-black side or top bars cut first."""
    with Image.open(path) as source:
        if not crop:
            return np.asarray(source.convert("RGB").resize(size, Image.BOX))
        img = np.asarray(source.convert("RGB"))
    lit = img.max(axis=2) > 8
    rows, cols = np.flatnonzero(lit.any(axis=1)), np.flatnonzero(lit.any(axis=0))
    if rows.size and cols.size:
        box = img[rows[0]:rows[-1] + 1, cols[0]:cols[-1] + 1]
        h, w = box.shape[:2]
        if w >= img.shape[1] * 0.7 and h >= img.shape[0] * 0.7:
            img = box
    if img.shape[1::-1] != size:
        img = np.asarray(Image.fromarray(img).resize(size, Image.BOX))
    return img


def grid_mae(error):
    h, w = error.shape
    cw, ch = w // GRID[0], h // GRID[1]
    return [[round(float(error[r * ch:(r + 1) * ch, c * cw:(c + 1) * cw].mean()), 2) for c in range(GRID[0])]
            for r in range(GRID[1])]


def color_diff(native, ref, ignore):
    yn, yr = gfx_oracle.luma(native.astype(float)), gfx_oracle.luma(ref.astype(float))
    error = gfx_oracle.color_error(native, ref, yn - yr)
    for x, y, w, h in ignore:
        error[y:y + h, x:x + w] = 0
    return yn, yr, error


def measure(native, ref, ignore, diff=None):
    yn, yr, error = diff or color_diff(native, ref, ignore)
    H, W = error.shape
    ix, iy = slice(W // 8, W - W // 8), slice(H // 6, H - H // 6)
    tile, region = gfx_oracle.worst_tile(error)
    bad = (error > 42.0)
    top = float(error[H // 6:H // 2, ix].mean())
    bottom = float(error[H // 2:H - H // 6, ix].mean())
    seam = float(np.abs(error[H // 2 - 4:H // 2, ix].mean(axis=0) - error[H // 2:H // 2 + 4, ix].mean(axis=0)).mean())
    leak = yn[:H // 2] - yr[:H // 2]
    glare = np.where(error[:H // 2] > 0, np.maximum(leak, 0), 0)
    mirror = np.flipud(yr[H // 2:H // 2 * 2])
    corr = float(np.corrcoef(leak.ravel(), mirror.ravel())[0, 1]) if leak.std() > 1e-6 and mirror.std() > 1e-6 else 0.0
    ys, xs = np.nonzero(error > 24.0)
    return error, {
        "global_ssim": round(gfx_oracle.ssim(yn, yr), 4),
        "interior_ssim": round(gfx_oracle.ssim(yn[iy, ix], yr[iy, ix]), 4),
        "ycbcr_mae": round(float(error.mean()), 2),
        "ycbcr_p99": round(float(np.percentile(error, 99)), 2),
        "worst_tile": {"x": region[0], "y": region[1], "rms": round(tile, 2)},
        "bad_tiles_pct": round(100.0 * float(bad.mean()), 2),
        "top_interior_mae": round(top, 2),
        "bottom_interior_mae": round(bottom, 2),
        "top_bottom_asymmetry": round(top / max(bottom, 2.0), 2),
        "upper_glare": round(float(glare.mean()), 2),
        "midline_seam_jump": round(seam, 2),
        "flipped_self_correlation": round(corr, 3),
        "crushed_native": round(float(np.mean((yr >= 16) & (yn <= .30 * yr))), 4),
    }, ([int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1] if xs.size else None)


def classify(m):
    tags = []
    fail = (m["interior_ssim"] < 0.78 or m["ycbcr_mae"] > 18.0 or (m["bad_tiles_pct"] > 8.5 and m["worst_tile"]["rms"] > 42.0)
            or (m["top_bottom_asymmetry"] >= 2.2 and m["top_interior_mae"] >= 16.0))
    if m["top_bottom_asymmetry"] >= 2.2 and m["top_interior_mae"] >= 16.0:
        tags.append("REGION_LEAK_UPPER")
        if m["flipped_self_correlation"] > 0.35 or m["midline_seam_jump"] > 14.0:
            tags.append("SCISSOR_OR_REFLECTION_QUAD")
    if m["bottom_interior_mae"] >= 16 and m["bottom_interior_mae"] >= 2.2 * max(2, m["top_interior_mae"]):
        tags.append("REGION_LEAK_LOWER")
        fail = True
    if "REGION_LEAK_UPPER" in tags and m.get("upper_glare", 0) >= 16:
        tags.append("GLARE")
    if m["crushed_native"] > 0.05:
        tags.append("CRUSHED_DARK")
    if fail:
        return "FAIL", ["EMU_MISMATCH"] + tags
    if m["interior_ssim"] < 0.86 or m["bad_tiles_pct"] > 5.0:
        return "WARN", ["EMU_DRIFT"] + tags
    return "PASS", tags


def sheet(path, native, ref, error, grid, title="Native"):
    """Reference | Native | 4x heatmap, the 8x6 grid on the heatmap, cells over 16 outlined."""
    h, w = error.shape
    heat = gfx_oracle.heatmap(np.minimum(error * 4.0, 255.0)).convert("RGB")
    d = ImageDraw.Draw(heat)
    cw, ch = w // GRID[0], h // GRID[1]
    for r, row in enumerate(grid):
        for c, v in enumerate(row):
            box = (c * cw, r * ch, (c + 1) * cw - 1, (r + 1) * ch - 1)
            d.rectangle(box, outline=(255, 40, 40) if v > 16.0 else (70, 70, 90), width=2 if v > 16.0 else 1)
            d.text((box[0] + 3, box[1] + 2), f"{v:.0f}", fill="white")
    out = Image.new("RGB", (3 * w + 32, h + 30), (24, 28, 35))
    dd = ImageDraw.Draw(out)
    for i, (label, img) in enumerate((("Reference", Image.fromarray(ref)), (title, Image.fromarray(native)),
                                      ("4x Heatmap", heat))):
        dd.text((8 + i * (w + 8), 8), label, fill="white")
        out.paste(img, (8 + i * (w + 8), 26))
    Path(path).parent.mkdir(parents=True, exist_ok=True)
    out.save(path)


def rank_passes(passes_json, error, threshold=24.0):
    """Each pass's changed pixels (its delta PNG) against the error mask: intersection over union, best first."""
    doc = json.loads(Path(passes_json).read_text(encoding="utf-8"))
    mask = error > threshold
    ranked = []
    for p in doc.get("passes", []):
        png = p.get("pass_png")
        if not png or not p.get("rt", {}).get("is_backbuffer"):
            continue
        delta = Path(passes_json).parent / png.replace("pass_", "delta_", 1)
        if not delta.exists():
            continue
        changed = load(delta, mask.shape[::-1]).max(axis=2) > 0
        union = int((changed | mask).sum())
        iou = float((changed & mask).sum()) / union if union else 0.0
        ranked.append({"pass_index": p["pass_index"], "pass_png": png, "draw_range": [p["draw_start"], p["draw_start"] + max(p["draw_count"] - 1, 0)],
                       "iou_with_error_mask": round(iou, 3), "state": p.get("state_summary", {})})
    return sorted(ranked, key=lambda r: -r["iou_with_error_mask"])[:5]


def reference_from_checkpoint(checkpoint, out, native=None, drivers=None):
    if drivers is None:
        with ref_backends.Backends() as drivers:
            return reference_from_checkpoint(checkpoint, out, native, drivers)
    return drivers.capture(checkpoint, Path(out) / "reference.png", native)


def compare_files(picture, ref_path, out, label="", passes=None, ignore=(), checkpoint=None):
    native, ref = load(picture), load(ref_path)
    error, metrics, bbox = measure(native, ref, ignore)
    status, tags = classify(metrics)
    grid = grid_mae(error)
    sheet(out / "diff_sheet.png", native, ref, error, grid)
    doc = {"schema": "phangrade.ref_compare.v1", "level_id": label, "status": status, "defect_tags": tags,
           "canonical_size": list(CANON), "metrics": metrics, "error_bbox_px": bbox, "grid_8x6_mae": grid,
           "culprit_passes": rank_passes(passes, error) if passes else [],
           "artifacts": {"reference_png": str(ref_path), "native_png": str(picture), "diff_sheet_png": str(out / "diff_sheet.png")}}
    vote = out / "dual_oracle.json"
    if checkpoint and vote.is_file() and json.loads(Path(checkpoint).read_text(encoding="utf-8"))["console"] in ("n64_mips", "n64"):
        doc["dual_oracle"] = json.loads(vote.read_text(encoding="utf-8"))
        result = doc["dual_oracle"]["status"]
        if result != "PASS":
            doc["defect_tags"].append(result)
            doc["status"] = "FAIL" if result == "CONFIRMED_PORT_BUG" else "WARN"
    (out / "ref_compare.json").write_text(json.dumps(doc, indent=1), encoding="utf-8")
    return doc


EMULATORS = ('ares', 'flycast', 'dolphin', 'xemu', 'mednafen', 'mgba', 'dir')


def _images(folder):
    paths = [p for p in folder.iterdir() if p.is_file()
             and p.suffix.lower() in ('.png', '.jpg', '.jpeg', '.bmp', '.webp')
             and not p.name.lower().startswith(('diff_', 'launcher.', 'timeline_collage.'))]
    frames = [p for p in paths if re.fullmatch(r'f\d+', p.stem, re.I)]
    return sorted(frames or paths, key=lambda p: [int(x) if x.isdigit() else x
                                                 for x in re.split(r'(\d+)', p.name.lower())])


def compare_run(run, ref_dir, out=None, window=2, ref_emu='dir', ignore=()):
    """Use ordered screenshots (including exported save-state previews) in DIR[/EMULATOR].
    Match fNNNN series by frame number, other images by stem or sequence position.
    Equal-error ties favour the nearest frame. Unmatched inputs fail the run.
    """
    if window < 0 or ref_emu not in EMULATORS:
        raise ValueError('expected nonnegative window and a supported reference source')
    paths = [Path(run)] if isinstance(run, (str, Path)) else list(map(Path, run))
    folder = len(paths) == 1 and paths[0].is_dir()
    games = _images(paths[0]) if folder else paths
    root = Path(ref_dir)
    if ref_emu != 'dir' and (root / ref_emu).is_dir():
        root /= ref_emu
    refs = _images(root)
    if not games or not refs:
        raise ValueError('need both game and reference screenshots')
    out = Path(out or (paths[0] if folder else games[0].parent))
    out.mkdir(parents=True, exist_ok=True)
    index = {p.stem.lower(): i for i, p in enumerate(refs)}
    numbered = {int(p.stem[1:]): j for j, p in enumerate(refs) if re.fullmatch(r'f\d+', p.stem, re.I)}
    numbers = sorted(numbered)
    cached = lru_cache(maxsize=12)(load)
    frames, missing, used = [], [], set()
    for i, path in enumerate(games):
        center = index.get(path.stem.lower(), i)
        if numbered and re.fullmatch(r'f\d+', path.stem, re.I):
            number = int(path.stem[1:])
            nearby = numbers[bisect_left(numbers, number-window):bisect_right(numbers, number+window)]
            candidates = {numbered[n]: n-number for n in nearby}
        else:
            indices = range(max(0, center-window), min(len(refs), center+window+1))
            candidates = {j: j-center for j in indices}
        if not candidates:
            missing.append(str(path))
            continue
        game = load(path, crop=False)
        best = None
        for j, offset in candidates.items():
            ref = cached(refs[j], crop=False)
            diff = color_diff(game, ref, ignore)
            rank = (float(diff[2].mean()), abs(offset))
            if best is None or rank < best[0]:
                best = rank, j, ref, diff
        _, j, ref, diff = best
        error, metrics, bbox = measure(game, ref, ignore, diff)
        verdict, tags = classify(metrics)
        if any(tag.startswith("REGION_LEAK_") for tag in tags):
            tags.append("REGION_LEAK")  # existing visual_diff.json consumers
        grid = grid_mae(error)
        row = dict(game=str(path), reference=str(refs[j]), offset=candidates[j], verdict=verdict,
                   metrics=metrics, error_bbox_px=bbox, grid=grid, tags=tags,
                   mean_delta=metrics["ycbcr_mae"], max_cell_delta=max(map(max, grid)),
                   upper_vs_lower=metrics["top_bottom_asymmetry"], ssim=metrics["global_ssim"])
        if row['verdict'] != 'PASS':
            name = f'diff_{path.stem}.png'
            suffix = 1
            while name.lower() in used:
                suffix += 1
                name = f'diff_{path.stem}_{suffix}.png'
            used.add(name.lower())
            sheet(out / name, game, ref, error, grid, 'Game')
            row['diff'] = name
        frames.append(row)
    counts = {v: sum(r['verdict'] == v for r in frames) for v in ('PASS', 'WARN', 'FAIL')}
    verdict = 'FAIL' if counts['FAIL'] or missing else 'WARN' if counts['WARN'] else 'PASS'
    doc = dict(verdict=verdict, counts=counts, unmatched=missing, ref_emu=ref_emu, window=window, frames=frames)
    (out / 'visual_diff.json').write_text(json.dumps(doc, indent=2), encoding='utf-8')
    return doc


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--native", required=True)
    ap.add_argument("--reference")
    ap.add_argument("--ref-dir", help="match --native folder or image against exported screenshots")
    ap.add_argument("--ref-emu", choices=EMULATORS, default="dir")
    ap.add_argument("--window", type=int, default=2)
    ap.add_argument("--checkpoint")
    ap.add_argument("--out", required=True)
    ap.add_argument("--passes-json")
    ap.add_argument("--label", default="")
    ap.add_argument("--ignore-rect", action="append", default=[])
    a = ap.parse_args(argv)
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    try:
        ignore = [tuple(int(v) for v in r.split(",")) for r in a.ignore_rect]
        if a.ref_dir:
            if a.reference or a.checkpoint or a.passes_json:
                ap.error("--ref-dir cannot be combined with --reference, --checkpoint or --passes-json")
            doc = compare_run(a.native, a.ref_dir, out, a.window, a.ref_emu, ignore)
            print(doc["verdict"], doc["counts"], "unmatched", len(doc["unmatched"]))
            return int(doc["verdict"] == "FAIL")
        if not a.reference and not a.checkpoint:
            raise ValueError("give --reference or --checkpoint")
        ref_path = a.reference or reference_from_checkpoint(a.checkpoint, out, a.native)
        doc = compare_files(a.native, ref_path, out, a.label, a.passes_json, ignore, a.checkpoint if not a.reference else None)
    except ref_backends.ERRORS as e:
        print(json.dumps({"error": str(e)}), file=sys.stderr)
        return 2
    status, tags, metrics = doc["status"], doc["defect_tags"], doc["metrics"]
    print(f"{status} {' '.join(tags)} interior_ssim={metrics['interior_ssim']} mae={metrics['ycbcr_mae']} "
          f"asym={metrics['top_bottom_asymmetry']} flip={metrics['flipped_self_correlation']} -> {out / 'ref_compare.json'}")
    return 1 if status == "FAIL" else 0


if __name__ == "__main__":
    sys.exit(main())
