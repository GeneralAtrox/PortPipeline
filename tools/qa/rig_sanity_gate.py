"""Judge captured frames for broken character rigs and bone matrices, from frame.jsonl alone.

Nearest existing: port/tools/frame_capture_view.py - shows a capture's events and pictures; it judges nothing. This clusters
opaque 3D draws into rigs, flags collapsed or folded ones and non-finite vertices, and reads the per-draw "rig" record
(port/base/rig_probe.h); captures without that record get the box-only checks. No emulator or GPU is needed.
False alarms are guarded six ways: HUD quads; floor shadows (a run of draws on one tiny swatch over a caster); prone bodies
(long, not packed); crouches and rolls (one rig in one checkpoint is only WARN until something backs it); camera distance
(height over 1/w, far-LOD specks skipped); near-plane walls and mirrored halves (large draws never cluster, flipped cull).
usage:
  py -3.12 tools/qa/rig_sanity_gate.py --frame-dir DIR [--frame-dir DIR2 ...]
    [--scene-json dump.json] [--baseline-dir OFFLINE_DIR] [--tier1 parity.json] [--strict] [--out rig_qa.json]
Writes phangrade.rig_qa.v1; exit 0 PASS or WARN, 1 FAIL, 2 input error (a capture with no boxes and no rig record is not a pass).
"""
import argparse
import json
import math
import statistics
import sys
from collections import Counter
from pathlib import Path

SCHEMA = "phangrade.rig_qa.v1"
SUPPRESSED = ("hud_2d_quads", "planar_shadow_draws", "env_nearplane_walls", "prone_extended_bodies", "far_lod_rigs",
              "mirrored_inversions", "baseline_nan")
JOIN_GAP, JOIN_MARGIN = 12, 0.025      # draws and share of the target within which sub-meshes join one rig
MIN_SUBMESHES, MIN_VTX, MIN_SKINNED_VTX, COHERENT_PACK = 15, 600, 450, 0.8
ENV_W, ENV_H = 0.22, 0.30              # a draw larger than this share of the target is scenery, not a limb
SWATCH_PX, SHADOW_RUN, PANE_HEIGHT, PANE_PACK = 8, 6, 0.25, 2.0
FOLD_PACK, FOLD_H, FOLD_W = 2.05, 0.28, 0.18
BASE_HEIGHT, PRONE_EXTENT, PRONE_PACK = 0.25, 0.60, 1.85
FAR_LOD_PX, PERSIST_FRAMES = 32, 12
RIG_CODES = ("RIG_HEIGHT_COLLAPSE", "RIG_LIMB_FOLD_OVERDRAW")
NEEDS_BACKING = RIG_CODES + ("DEGENERATE_TRI_SPIKE", "TRI_CENTROID_COLLAPSE")


def load_frame(folder):
    path, summary = Path(folder) / "frame.jsonl", Path(folder) / "summary.json"
    if not path.exists() and (path.parent / "draws.jsonl").is_file():
        path = path.parent / "draws.jsonl"
    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    draws = [row for row in (json.loads(line) for line in lines if line.strip()) if row.get("k") == "draw"]
    if not draws:
        raise ValueError(f"{path}: no draw records")
    if path.name == "draws.jsonl":
        frames = {draw["vblank"] for draw in draws}
        if len(frames) != 1:
            raise ValueError(f"{path}: expected a single captured vblank")
        return frames.pop(), draws
    return (json.loads(summary.read_text(encoding="utf-8")).get("frame") if summary.is_file() else None), draws


def box_of(draw):
    box = draw.get("bbox_px") or ()
    return box if len(box) == 4 and all(isinstance(v, (int, float)) and math.isfinite(v) for v in box) else None


def texture_key(draw):
    return tuple(t.get("sha256") or t.get("addr") for t in draw.get("textures", []))


def number(draw):
    return draw.get("draw", draw.get("n", 0))


def opaque_3d(draw):
    return not draw.get("blend", {}).get("enable") and draw.get("depth", {}).get("write", True)


def is_hud(draw):
    rig, box = draw.get("rig") or {}, box_of(draw)
    if rig.get("ortho") or draw.get("vtx_count", 0) > 6:
        return bool(rig.get("ortho"))
    full = (box[2] - box[0]) * (box[3] - box[1]) if box else 0
    flat = full > 0 and (rig.get("inv_w") or [0, 0, 0, 1])[3] < 1e-5 and 0.98 <= rig.get("tri_area_px2", 0) / full <= 1.02
    return draw.get("cull") == "none" or flat


def is_env(draw):
    box, target = box_of(draw), draw["target"]
    return not box or box[2] - box[0] > ENV_W * target["w"] or box[3] - box[1] > ENV_H * target["h"]


def union(boxes):
    return [min(b[0] for b in boxes), min(b[1] for b in boxes), max(b[2] for b in boxes), max(b[3] for b in boxes)]


def touches(a, b, draw):
    """Whether two boxes meet, within the join margin of the draw's target."""
    mx, my = JOIN_MARGIN * draw["target"]["w"], JOIN_MARGIN * draw["target"]["h"]
    return a[0] <= b[2] + mx and b[0] <= a[2] + mx and a[1] <= b[3] + my and b[1] <= a[3] + my


def pack_of(draws, box):
    """Sum of the sub-mesh box areas over the area of the box around them all."""
    return sum((b[2] - b[0]) * (b[3] - b[1]) for b in map(box_of, draws)) / max((box[2] - box[0]) * (box[3] - box[1]), 1.0)


def cluster(draws):
    """Draws submitted close together in one scissor, each touching one of the last few: one rig's sub-meshes. Only recent
    boxes are tested, never the cluster's union, which would let one scattered group swallow the rig drawn after it."""
    out = []
    for d in draws:
        box, key, n = box_of(d), tuple(d.get("scissor", ())), number(d)
        hits = [c for c in out if c["scissor"] == key and n - c["last"] <= JOIN_GAP
                and any(n - number(m) <= JOIN_GAP and touches(box_of(m), box, d) for m in c["draws"])]
        if not hits:
            hits = [{"scissor": key, "last": n, "box": box, "draws": []}]
            out.append(hits[0])
        head = hits[0]
        for other in hits[1:]:
            head["draws"] += other["draws"]
            head["box"] = union([head["box"], other["box"]])
            out.remove(other)
        head["draws"].append(d)
        head["box"], head["last"] = union([head["box"], box]), n
    return coalesce(out)


def coalesce(parts):
    """A limb drawn after a jump starts a new group. Rejoin neighbours that together still make one body: overlapping
    sub-meshes (pack), not a sparse scatter that happens to surround a rig."""
    out = []
    for c in sorted(parts, key=lambda c: number(c["draws"][0])):
        head = out[-1] if out else None
        if head and head["scissor"] == c["scissor"] and number(c["draws"][0]) - head["last"] <= JOIN_GAP:
            draws, box = head["draws"] + c["draws"], union([head["box"], c["box"]])
            if touches(head["box"], c["box"], c["draws"][0]) and pack_of(draws, box) >= COHERENT_PACK:
                head.update(draws=draws, box=box, last=c["last"])
                continue
        out.append(c)
    return out


def shadow_runs(draws):
    """Consecutive draws on one solid swatch: how a flattened copy of a character is drawn on the floor."""
    runs, run, key = [], [], None
    for d in draws + [None]:
        tex = (d or {}).get("textures") or []
        swatch = bool(tex) and tex[0].get("w", 99) <= SWATCH_PX and tex[0].get("h", 99) <= SWATCH_PX
        this = (texture_key(d), tuple(d.get("scissor", ()))) if swatch else None
        if this != key:
            if key and len(run) >= SHADOW_RUN:
                runs.append(run)
            run, key = [], this
        if swatch:
            run.append(d)
    return runs


def rigs_of(draws, counts):
    """(rigs, shadow draw ids): HUD quads, scenery and floor shadows are set aside and counted."""
    solid = [d for d in draws if opaque_3d(d)]
    hud = {id(d) for d in solid if is_hud(d)}
    env = {id(d) for d in solid if id(d) not in hud and is_env(d)}
    counts["hud_2d_quads"] += len(hud) + len(draws) - len(solid)
    counts["env_nearplane_walls"] += len(env)
    keep = [d for d in solid if id(d) not in hud and id(d) not in env]
    runs = shadow_runs(keep)
    in_run = {id(d) for run in runs for d in run}
    casters = [c for c in cluster([d for d in keep if id(d) not in in_run]) if len(c["draws"]) >= SHADOW_RUN]
    shadows = set()
    for run in runs:
        box, scissor = union([box_of(d) for d in run]), tuple(run[0].get("scissor", ()))
        if any(c["scissor"] == scissor and touches(c["box"], box, run[0]) for c in casters):
            shadows |= {id(d) for d in run}
    counts["planar_shadow_draws"] += len(shadows)
    rigs = []
    for c in cluster([d for d in keep if id(d) not in shadows]):
        parts, box, vtx = c["draws"], c["box"], sum(d.get("vtx_count", 0) for d in c["draws"])
        skinned = len(parts) == 1 and vtx >= MIN_SKINNED_VTX and ((parts[0].get("rig") or {}).get("mat") or {}).get("checked", 0) > 1
        if not skinned and (len(parts) < MIN_SUBMESHES or vtx < MIN_VTX):
            continue
        target, width, height = parts[0]["target"], box[2] - box[0], box[3] - box[1]
        if width < FAR_LOD_PX and height < FAR_LOD_PX:
            counts["far_lod_rigs"] += 1
            continue
        depths = [d["rig"]["inv_w"][1] for d in parts if d.get("rig") and d["rig"].get("inv_w", [0, 0])[1] > 0]
        rigs.append({"draw_range": [min(map(number, parts)), max(map(number, parts))], "submesh_count": len(parts),
                     "vtx_count": vtx, "bbox_px": [round(v, 1) for v in box], "scissor_px": list(c["scissor"]),
                     "target": [target["w"], target["h"]], "width": width, "height": height,
                     "pack": pack_of(parts, box), "foot_y": box[3] / target["h"],
                     "inv_w": statistics.median(depths) if depths else None,
                     "textures": {texture_key(d) for d in parts}})
    return rigs, shadows


def metric_size(rig):
    """(height, larger side) in units a camera zoom does not change: over 1/w, or over the floor line without depth."""
    scale = rig["inv_w"] * rig["target"][1] if rig["inv_w"] else max(rig["foot_y"], 0.5) * rig["target"][1]
    return rig["height"] / scale, max(rig["width"], rig["height"]) / scale


def match_baseline(rig, baseline):
    scored = [(len(rig["textures"] & b["textures"]) / max(len(rig["textures"] | b["textures"]), 1), b) for b in baseline]
    score, best = max(scored, key=lambda s: s[0], default=(0, None))
    return best if score >= 0.5 and best["pack"] <= PRONE_PACK and bool(best["inv_w"]) == bool(rig["inv_w"]) else None


def judge_rig(rig, rigs, baseline, counts):
    """[(code, metrics, sentence)] for one rig."""
    (tw, th), pack, out, height, width = rig["target"], rig["pack"], [], rig["height"], rig["width"]
    metrics = {"width_px": round(width, 1), "height_px": round(height, 1), "height_norm": round(height / th, 3),
               "foot_y_norm": round(rig["foot_y"], 3), "overdraw_pack_ratio": round(pack, 2)}
    scissor = rig["scissor_px"]
    if len(scissor) == 4 and 0 < scissor[2] - scissor[0] < 0.5 * tw:
        ratio = height / max(scissor[3] - scissor[1], 1)
        metrics["pane_height_ratio"] = round(ratio, 3)
        if ratio < PANE_HEIGHT and pack > PANE_PACK:
            out.append(("RIG_HEIGHT_COLLAPSE", metrics, f"height is {ratio:.3f} of its pane (< {PANE_HEIGHT}) "
                        f"with overdraw_pack={pack:.2f}"))
        return out
    floor = max(rig["foot_y"], 0.5)
    if pack > FOLD_PACK and height / th < FOLD_H * floor and width / tw < FOLD_W * floor:
        out.append(("RIG_LIMB_FOLD_OVERDRAW", metrics, f"{rig['submesh_count']} sub-meshes piled into {width:.0f}x"
                    f"{height:.0f} px with overdraw_pack={pack:.2f} (> {FOLD_PACK})"))
    mine, extent = metric_size(rig)
    base = match_baseline(rig, baseline)
    if base:
        (ref, ref_extent), source = metric_size(base), "the offline baseline"
    else:  # without a baseline, only a packed rig is compared with the healthy rigs beside it
        peers = [metric_size(r) for r in rigs if r is not rig and r["pack"] <= PRONE_PACK and bool(r["inv_w"]) == bool(rig["inv_w"])]
        if not peers or pack <= PANE_PACK:
            return out
        ref, ref_extent = statistics.median(p[0] for p in peers), statistics.median(p[1] for p in peers)
        source = "the healthy rigs in the frame"
    if mine < BASE_HEIGHT * ref:
        if extent >= PRONE_EXTENT * ref_extent and pack <= PRONE_PACK:
            counts["prone_extended_bodies"] += 1
        else:
            out.append(("RIG_HEIGHT_COLLAPSE", metrics, f"height is {mine / ref:.2f} of {source} (< {BASE_HEIGHT})"))
    return out


def judge_draws(draws, shadows, base_draws, counts):
    """{code: [(draw, value)]} from the per-draw capture and rig records."""
    found = {}
    culls = Counter(d.get("cull") for d in draws if ((d.get("rig") or {}).get("mat") or {}).get("inverted", 1) == 0)
    usual = culls.most_common(1)[0][0] if culls else None
    base = {(texture_key(d), d.get("vtx_count")): d for d in base_draws}
    bad = {id(d): max(d.get("nan_inf", 0), (d.get("rig") or {}).get("nan_inf", 0)) for d in draws + base_draws}
    nans = [d for d in draws if bad[id(d)]]
    if nans and sum(bad[id(d)] for d in nans) <= sum(bad[id(d)] for d in base_draws):
        counts["baseline_nan"] += len(nans)
    elif nans:
        found["VERTEX_NAN_INF"] = [(d, bad[id(d)]) for d in nans]
    for d in draws:
        rig = d.get("rig")
        if not rig or not opaque_3d(d) or id(d) in shadows or is_hud(d):
            continue

        def add(code, value):
            found.setdefault(code, []).append((d, value))
        if rig.get("coord_spike", 0):
            add("VERTEX_COORD_SPIKE", rig["coord_spike"])
        total, box = rig.get("tri_total", 0), box_of(d)
        if total >= 12:
            ratio = (rig.get("tri_zero_area", 0) + rig.get("tri_sliver", 0)) / total
            old = (base.get((texture_key(d), d.get("vtx_count"))) or {}).get("rig")
            jump = old and ratio - (old.get("tri_zero_area", 0) + old.get("tri_sliver", 0)) / max(old.get("tri_total", 0), 1)
            if ratio > 0.75 or (jump or 0) >= 0.45:
                add("DEGENERATE_TRI_SPIKE", round(ratio, 3))
            if box and not is_env(d) and 0 < rig.get("centroid_rms_px", 1e9) < 0.08 * max(box[2] - box[0], box[3] - box[1]):
                add("TRI_CENTROID_COLLAPSE", rig["centroid_rms_px"])
        mat = rig.get("mat") or {}
        for field, code in (("nan_inf", "MATRIX_NAN_INF"), ("pancake", "MATRIX_PANCAKE_SCALE"),
                            ("singular", "MATRIX_SINGULAR_SHEAR"), ("shear", "MATRIX_NON_ORTHONORMAL")):
            if mat.get(field):
                add(code, mat[field])
        if not mat.get("shear") and mat.get("checked", 0) > 1 and 0.02 <= mat.get("scale_ratio_min", 1) < 0.125:
            add("MATRIX_NON_ORTHONORMAL", mat["scale_ratio_min"])
        if mat.get("inverted"):
            if usual and d.get("cull") != usual:
                counts["mirrored_inversions"] += 1
            else:
                add("MATRIX_INVERTED_DET", mat["inverted"])
    return found


def analyse(folders, baseline_dir=None, tier1=None, strict=False):
    counts, anomalies, listed = Counter(), [], []
    base_draws = load_frame(baseline_dir)[1] if baseline_dir else []
    baseline = rigs_of(base_draws, Counter())[0] if base_draws else []
    for folder in folders:
        frame, draws = load_frame(folder)
        if not any(box_of(d) or d.get("rig") for d in draws):
            raise ValueError(f"{folder}: no draw has bbox_px or rig, nothing can be judged")
        rigs, shadows = rigs_of(draws, counts)
        where = {"frame": frame, "frame_dir": str(folder)}
        for code, hits in judge_draws(draws, shadows, base_draws, counts).items():
            numbers = [number(d) for d, _ in hits]
            metrics, detail = {"draws": len(hits)}, f"{len(hits)} draw(s)"
            if code.startswith("VERTEX_"):
                metrics["vertices"] = sum(v for _, v in hits)
                detail += f", {metrics['vertices']} vertices"
            anomalies.append(dict(where, tier=2, code=code, draw_range=[min(numbers), max(numbers)], draws=numbers[:32],
                                  metrics=metrics, detail=detail))
        for index, rig in enumerate(rigs, 1):
            name, flags = f"rig_{index:02}", judge_rig(rig, rigs, baseline, counts)
            public = {k: rig[k] for k in ("draw_range", "submesh_count", "vtx_count", "scissor_px", "bbox_px", "target")}
            listed.append(dict(public, **where, rig_id=name, pack=round(rig["pack"], 2), width_px=round(rig["width"], 1),
                               height_px=round(rig["height"], 1), status="FLAG" if flags else "PASS"))
            for code, metrics, detail in flags:
                anomalies.append(dict(public, **where, tier=2, code=code, rig_id=name, metrics=metrics, detail=detail,
                                      textures=rig["textures"]))
    settle(anomalies, tier1, strict)
    fails = sum(a["severity"] == "FAIL" for a in anomalies)
    return {"schema": SCHEMA, "verdict": "FAIL" if fails else "WARN" if anomalies else "PASS",
            "tiers_run": (["tier1_rollback_parity"] if tier1 else []) + ["tier2_rig_sanity"],
            "summary": {"fail_count": fails, "warn_count": len(anomalies) - fails, "rigs_evaluated": len(listed),
                        "rigs_failed": sum(a["severity"] == "FAIL" and a["code"] in RIG_CODES for a in anomalies),
                        "guardrails_suppressed": {k: counts[k] for k in SUPPRESSED}},
            "anomalies": anomalies, "rigs": listed, **({"tier1_rollback_parity": tier1} if tier1 else {})}


def settle(anomalies, tier1, strict):
    """The temporal guardrail: a shape flagged once may be a roll or a tuck, so it needs something to back it."""
    diverged = bool(tier1) and "ROLLBACK_FRAME_DIVERGENCE" in tier1.get("anomalies", [])
    rigs = [a for a in anomalies if a["code"] in RIG_CODES]
    nan_in = {a["frame_dir"] for a in anomalies if a["code"] == "VERTEX_NAN_INF"}
    for a in anomalies:
        if a["code"] not in NEEDS_BACKING:
            a["severity"] = "FAIL"
            continue
        later = a["code"] in RIG_CODES and any(
            b["frame_dir"] != a["frame_dir"] and b["textures"] & a["textures"]
            and (None in (a["frame"], b["frame"]) or abs(a["frame"] - b["frame"]) >= PERSIST_FRAMES) for b in rigs)
        a["backed_by"] = [why for why, true in (
            ("--strict", strict), ("Tier 1 divergence", diverged), ("non-finite vertices", a["frame_dir"] in nan_in),
            ("two or more rigs in the frame", len({b["rig_id"] for b in rigs if b["frame_dir"] == a["frame_dir"]}) >= 2),
            ("a second checkpoint", later)) if true]
        a["severity"] = "FAIL" if a["backed_by"] else "WARN"
    for a in anomalies:
        a.pop("textures", None)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--frame-dir", action="append", required=True, help="a capture folder holding frame.jsonl; may repeat")
    ap.add_argument("--scene-json", help="the scene dump beside the capture: game, console and netplay mode")
    ap.add_argument("--baseline-dir", help="the same moment captured offline")
    ap.add_argument("--tier1", help="parity_rollback_gate.py's JSON report")
    ap.add_argument("--strict", action="store_true", help="a single unbacked rig flag is a FAIL")
    ap.add_argument("--out", help="write the report here as well")
    args = ap.parse_args(argv)
    try:
        tier1 = json.loads(Path(args.tier1).read_text(encoding="utf-8")) if args.tier1 else None
        report = analyse(args.frame_dir, args.baseline_dir, tier1, args.strict)
        if args.scene_json:
            scene = json.loads(Path(args.scene_json).read_text(encoding="utf-8", errors="replace"))
            report.update(game=str(scene.get("task", "")).lower(), netplay_mode=scene.get("netplay", {}).get("mode"),
                          console="dreamcast_sh4" if str(scene.get("format", "")).startswith("dcport") else None)
    except (OSError, ValueError, KeyError, TypeError) as error:
        print(f"rig_sanity_gate: {error}", file=sys.stderr)
        return 2
    if args.out:
        Path(args.out).write_text(json.dumps(report, indent=1) + "\n", encoding="utf-8")
    summary = report["summary"]
    print(f"rig_sanity_gate: {report['verdict']} rigs={summary['rigs_evaluated']} fail={summary['fail_count']} "
          f"warn={summary['warn_count']} suppressed={summary['guardrails_suppressed']}")
    for a in report["anomalies"]:
        print(f"  {a['severity']} {a['code']} frame {a['frame']} draws {a['draw_range'][0]}..{a['draw_range'][1]}: {a['detail']}")
    return 1 if report["verdict"] == "FAIL" else 0


if __name__ == "__main__":
    sys.exit(main())
