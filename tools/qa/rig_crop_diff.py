"""Zoomed Reference | Port | 4x heatmap sheets of flagged rigs, scored over each rig's rectangle only.

Nearest existing: tools/qa/ref_compare.py - compares whole frames at the console's 640x480, where one broken character barely
moves a score. This crops the port's own picture to each rig rig_sanity_gate.py flagged and scores that alone. Its loader and
gfx_oracle's measures are used.

usage:
  py -3.12 tools/qa/rig_crop_diff.py --port final.png --reference ref.png --out DIR
    [--rig-json rig_qa.json] [--frame-dir DIR_IN_THAT_REPORT] [--bbox x0,y0,x1,y1]...

--bbox is in the port picture's pixels; a report's rectangles are scaled from their render target to the picture. Writes
crop_rig_NN.png, rig_triage_sheet.png and rig_crop.json.
Scores are taken at the console's 480 lines, so an emulator's 640x480 reference is not marked down for being soft.
Exit 0 PASS, WARN or nothing flagged, 1 FAIL, 2 input error.
"""
import argparse
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / "port" / "tools"))
import gfx_oracle  # noqa: E402
sys.path.insert(0, str(HERE.parents[1]))
from tools.qa import ref_compare  # noqa: E402

PAD, MIN_CROP, ZOOM, MAX_PANEL = 0.25, 256, 2.0, 1024
LINES, WINDOW = 480, 16          # the height scores are taken at, and the side of one SSIM window there
SSIM_FAIL, SSIM_WARN, MAE_FAIL, IOU_FAIL = 0.72, 0.84, 22.0, 0.55
SILHOUETTE_STEP = 28          # how far from the backdrop's colour a pixel must be to count as the body


def lit_box(img):
    """The picture inside any black bars; the whole image when the bars would be more than 30% of a side."""
    lit = img.max(axis=2) > 8
    rows, cols = np.flatnonzero(lit.any(axis=1)), np.flatnonzero(lit.any(axis=0))
    h, w = lit.shape
    if rows.size and cols[-1] - cols[0] + 1 >= 0.7 * w and rows[-1] - rows[0] + 1 >= 0.7 * h:
        return int(cols[0]), int(rows[0]), int(cols[-1]) + 1, int(rows[-1]) + 1
    return 0, 0, w, h


def load_pair(port_path, reference_path):
    """Both pictures at the port's size, the reference laid over the port's picture area."""
    with Image.open(port_path) as source:
        port = np.asarray(source.convert("RGB"))
    x0, y0, x1, y1 = lit_box(port)
    ref = np.zeros_like(port)
    ref[y0:y1, x0:x1] = ref_compare.load(reference_path, size=(x1 - x0, y1 - y0))
    return port, ref


def crop_rect(box, width, height):
    """The rig with a quarter of its size around it, at least 256 pixels square, kept inside the picture."""
    out = []
    for low, high, limit in ((box[0], box[2], width), (box[1], box[3], height)):
        span = min(max((high - low) * (1 + 2 * PAD), MIN_CROP), limit)
        start = min(max((low + high - span) / 2, 0), limit - span)
        out.append((int(start), int(round(start + span))))
    return out[0][0], out[1][0], out[0][1], out[1][1]


def silhouette_iou(port, ref):
    """Overlap of what stands out from the reference crop's rim colour in each picture."""
    rim = np.concatenate([ref[0], ref[-1], ref[:, 0], ref[:, -1]])
    backdrop = np.median(rim, axis=0)
    a, b = (np.abs(img.astype(float) - backdrop).max(axis=2) > SILHOUETTE_STEP for img in (port, ref))
    union = int((a | b).sum())
    return float((a & b).sum() / union) if union else 1.0


def console_size(img, scale):
    size = (max(1, round(img.shape[1] / scale)), max(1, round(img.shape[0] / scale)))
    return np.asarray(Image.fromarray(img).resize(size, Image.BOX))


def local_ssim(x, y):
    """The mean over small windows: one figure gone from a busy rectangle barely moves a single whole-picture window."""
    return float(np.mean([gfx_oracle.ssim(x[r:r + WINDOW, c:c + WINDOW], y[r:r + WINDOW, c:c + WINDOW])
                          for r in range(0, x.shape[0], WINDOW) for c in range(0, x.shape[1], WINDOW)]))


def score(port, ref, box, scale):
    """Scores for the rig's rectangle; the silhouette also takes the margin around it, for the backdrop's colour."""
    port, ref = console_size(port, scale), console_size(ref, scale)
    x0, y0 = (max(int(v / scale), 0) for v in box[:2])
    x1, y1 = (int(np.ceil(v / scale)) for v in box[2:])
    p, r = port[y0:y1, x0:x1], ref[y0:y1, x0:x1]
    yp, yr = gfx_oracle.luma(p.astype(float)), gfx_oracle.luma(r.astype(float))
    m = {"roi_ssim": round(local_ssim(yp, yr), 4),
         "roi_ycbcr_mae": round(float(gfx_oracle.color_error(p, r, yp - yr).mean()), 2),
         "silhouette_iou": round(silhouette_iou(port, ref), 4)}
    why = [name for name, bad in (("roi_ssim", m["roi_ssim"] < SSIM_FAIL), ("roi_ycbcr_mae", m["roi_ycbcr_mae"] > MAE_FAIL),
                                  ("silhouette_iou", m["silhouette_iou"] < IOU_FAIL)) if bad]
    m.update(verdict="FAIL" if why else "WARN" if m["roi_ssim"] < SSIM_WARN else "PASS", failed=why)
    return m


def strip(port, ref, error, box, title):
    """Reference | Port with the rig's rectangle | 4x heatmap, zoomed."""
    h, w = error.shape
    zoom = min(ZOOM, MAX_PANEL / max(w, h))
    size = (round(w * zoom), round(h * zoom))
    panels = [Image.fromarray(ref), Image.fromarray(port),
              gfx_oracle.heatmap(np.minimum(error * 4.0, 255.0)).convert("RGB")]
    panels = [p.resize(size, Image.NEAREST) for p in panels]
    ImageDraw.Draw(panels[1]).rectangle([v * zoom for v in box], outline=(255, 40, 40), width=2)
    out = Image.new("RGB", (3 * size[0] + 32, size[1] + 44), (24, 28, 35))
    draw = ImageDraw.Draw(out)
    draw.text((8, 4), title, fill="white")
    for i, (label, panel) in enumerate(zip(("Reference", "Port", "4x heatmap"), panels)):
        draw.text((8 + i * (size[0] + 8), 22), label, fill="white")
        out.paste(panel, (8 + i * (size[0] + 8), 36))
    return out


def report_boxes(path, frame_dir, width, height):
    """[(label, box in picture pixels)] for every flagged rig of one captured frame in a rig_sanity_gate report."""
    report = json.loads(Path(path).read_text(encoding="utf-8"))
    flagged = [a for a in report["anomalies"] if a.get("bbox_px")]
    if frame_dir:
        flagged = [a for a in flagged if Path(a["frame_dir"]).resolve() == Path(frame_dir).resolve()]
    if len({a["frame_dir"] for a in flagged}) > 1:
        raise ValueError("the report flags rigs in several captures; name one with --frame-dir")
    boxes = {}
    for a in flagged:
        tw, th = a.get("target") or (width, height)
        box = tuple(v * s for v, s in zip(a["bbox_px"], (width / tw, height / th) * 2))
        boxes.setdefault(box, []).append(f"{a['code']} {a.get('rig_id', '')}".strip())
    return [(" + ".join(codes), box) for box, codes in boxes.items()]


def compare(port_path, reference_path, out, boxes):
    port, ref = load_pair(port_path, reference_path)
    height, width = port.shape[:2]
    whole = gfx_oracle.ssim(gfx_oracle.luma(port.astype(float)), gfx_oracle.luma(ref.astype(float)))
    out = Path(out)
    out.mkdir(parents=True, exist_ok=True)
    crops, strips = [], []
    for index, (label, box) in enumerate(boxes, 1):
        x0, y0, x1, y1 = crop_rect(box, width, height)
        if box[2] <= 0 or box[3] <= 0 or box[0] >= width or box[1] >= height:
            raise ValueError(f"the rectangle {[round(v) for v in box]} lies outside the {width}x{height} picture")
        p, r = port[y0:y1, x0:x1], ref[y0:y1, x0:x1]
        inside = (box[0] - x0, box[1] - y0, box[2] - x0, box[3] - y0)
        metrics = score(p, r, inside, max(height / LINES, 1.0))
        error = gfx_oracle.color_error(p, r, gfx_oracle.luma(p.astype(float)) - gfx_oracle.luma(r.astype(float)))
        name = f"crop_rig_{index:02}.png"
        title = (f"{label}  {metrics['verdict']}  ssim {metrics['roi_ssim']}  mae {metrics['roi_ycbcr_mae']}  "
                 f"iou {metrics['silhouette_iou']}  (whole frame ssim {whole:.3f})")
        image = strip(p, r, error, inside, title)
        image.save(out / name)
        strips.append(image)
        crops.append(dict(metrics, label=label, bbox_px=[round(v, 1) for v in box], crop_px=[x0, y0, x1, y1], file=name))
    if strips:
        page = Image.new("RGB", (max(s.width for s in strips), sum(s.height for s in strips)), (24, 28, 35))
        top = 0
        for s in strips:
            page.paste(s, (0, top))
            top += s.height
        page.save(out / "rig_triage_sheet.png")
    verdicts = {c["verdict"] for c in crops}
    verdict = next((v for v in ("FAIL", "WARN", "PASS") if v in verdicts), "NOTHING_FLAGGED")
    report = {"schema": "phangrade.rig_crop.v1", "verdict": verdict, "global_ssim": round(float(whole), 4), "crops": crops}
    (out / "rig_crop.json").write_text(json.dumps(report, indent=1) + "\n", encoding="utf-8")
    return report


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ("--port", "--reference", "--out"):
        ap.add_argument(name, required=True)
    ap.add_argument("--rig-json", help="rig_sanity_gate.py's report")
    ap.add_argument("--frame-dir", help="which of the report's captures the port picture is")
    ap.add_argument("--bbox", action="append", default=[], help="x0,y0,x1,y1 in the port picture; may repeat")
    args = ap.parse_args(argv)
    if not args.rig_json and not args.bbox:
        ap.error("give --rig-json or --bbox")
    try:
        with Image.open(args.port) as picture:
            width, height = picture.size
        boxes = report_boxes(args.rig_json, args.frame_dir, width, height) if args.rig_json else []
        for text in args.bbox:
            box = tuple(float(v) for v in text.split(","))
            if len(box) != 4 or box[0] >= box[2] or box[1] >= box[3]:
                raise ValueError(f"--bbox {text}: want x0,y0,x1,y1")
            boxes.append((f"bbox {text}", box))
        report = compare(args.port, args.reference, args.out, boxes)
    except (OSError, ValueError, KeyError, TypeError) as error:
        print(f"rig_crop_diff: {error}", file=sys.stderr)
        return 2
    print(f"rig_crop_diff: {report['verdict']} crops={len(report['crops'])} global_ssim={report['global_ssim']}")
    for c in report["crops"]:
        print(f"  {c['verdict']} {c['label']}: roi_ssim={c['roi_ssim']} mae={c['roi_ycbcr_mae']} iou={c['silhouette_iou']}")
    return 1 if report["verdict"] == "FAIL" else 0


if __name__ == "__main__":
    sys.exit(main())
