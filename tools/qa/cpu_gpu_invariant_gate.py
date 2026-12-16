"""Judge what the translated CPU and the HLE SDK handed the GPU, from a capture's draw records and game log alone.

A GPU-pack replay renders the port's own draw list on both sides, so a vertex, matrix or constant the CPU side got wrong
scores as a match. This gate reads the invariants the frame-capture writers record per draw (port/base/rig_probe.h's
"rig" member, pos_nan_inf / uv_nan_inf, tex_zero, proj_det, const_nan_inf) and the HLE contract lines of game.log:
  - a non-finite position is a FAIL unless an emulator baseline of the same scene has as many (--baseline-draws);
  - a non-finite texture coordinate is tracked apart (UV_NAN_INF, WARN): retail data can hold one (a packed 0xffc0ffc0
    UV), so it fails only when the baseline shows fewer;
  - each draw's matrix probe is judged on its own, so a single-draw GPU-skinned mesh is judged without a rig cluster;
  - a textured draw reading all-zero memory, a singular projection, NaN shader constants, empty or all-black frames,
    an incomplete display (FB_R_CTRL / FB_R_SIZE) and refused contiguous allocations are reported.
No emulator or GPU is needed.

Nearest existing: tools/qa/rig_sanity_gate.py - clusters draws into character rigs and judges their shape; it folds every
non-finite vertex into one VERTEX_NAN_INF, needs 15 sub-meshes or a cluster to look at a draw, and reads no texture,
constant or log contract. This keeps position and UV faults apart and judges every draw's own probes.
usage:
  py -3.12 tools/qa/cpu_gpu_invariant_gate.py --draws DIR_OR_JSONL [--draws ...] [--log game.log]
      [--baseline-draws EMU_DIR_OR_JSONL] [--strict] [--out invariants.json]
Writes phangrade.cpu_gpu_invariants.v1; exit 0 PASS or WARN, 1 FAIL (WARN too with --strict), 2 input error.
"""
import argparse
import json
import math
import re
import sys
from pathlib import Path

SCHEMA = "phangrade.cpu_gpu_invariants.v1"
SKINNED_VTX = 450            # rig_sanity_gate.MIN_SKINNED_VTX: a single draw this large may be a GPU-skinned body
DEGENERATE_RATIO, MIN_TRIS = 0.75, 12
PROJ_DET_MIN = 1e-12
BLACK_PCT = 90.0
SEVERITY = {"FAIL": 2, "WARN": 1, "INFO": 0}
DISPLAY = re.compile(r"display FB_R_CTRL ([0-9a-fA-F]{8}) FB_R_SOF1 [0-9a-fA-F]{8} FB_R_SOF2 [0-9a-fA-F]{8} "
                     r"FB_R_SIZE ([0-9a-fA-F]{8})")
REFUSED = re.compile(r"no contiguous memory for (\d+) bytes")


def find_records(path):
    path = Path(path)
    if path.is_file():
        return path
    for name in ("frame.jsonl", "draws.jsonl", "fcap/frame.jsonl"):
        if (path / name).is_file():
            return path / name
    raise ValueError(f"{path}: no frame.jsonl or draws.jsonl")


def load_records(path):
    rows = []
    for number, line in enumerate(find_records(path).read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        if line.strip():
            try:
                rows.append(json.loads(line))
            except json.JSONDecodeError as error:
                raise ValueError(f"{path}:{number}: {error}") from None
    if not any(r.get("k") == "draw" for r in rows):
        raise ValueError(f"{path}: no draw records")
    return rows


def drawn(rows):
    return [r for r in rows if r.get("k") == "draw" and r.get("drawn", True) is not False]


def number(draw):
    return draw.get("draw", draw.get("n", 0))


def vertices(draw):
    return draw.get("vtx_count", draw.get("verts", 0)) or 0


def rig_of(draw):
    return draw.get("rig") or {}


def is_3d(draw):
    return not rig_of(draw).get("ortho") and not draw.get("pretransformed")


def split_counts(draws):
    """(pos, uv, unsplit): vertices with a non-finite position, with non-finite texture coordinates, and draws whose
    nan_inf has no split (an older capture); pos falls back to the rig probe's count."""
    pos = uv = unsplit = 0
    for d in draws:
        if "pos_nan_inf" in d or "uv_nan_inf" in d:
            pos += d.get("pos_nan_inf", 0)
            uv += d.get("uv_nan_inf", 0)
        else:
            pos += rig_of(d).get("nan_inf", 0)
            unsplit += bool(d.get("nan_inf", 0))
    return pos, uv, unsplit


class Report:
    def __init__(self):
        self.findings = []

    def add(self, severity, code, source, draws, detail, **metrics):
        numbers = [number(d) for d in draws]
        self.findings.append({"code": code, "severity": severity, "source": str(source), "count": len(draws),
                              "draws": numbers[:32], "metrics": metrics, "detail": detail})

    def verdict(self, strict=False):
        worst = max((SEVERITY[f["severity"]] for f in self.findings), default=0)
        return "FAIL" if worst == 2 or (strict and worst == 1) else "WARN" if worst == 1 else "PASS"


def judge_nan(report, source, draws, baseline):
    """Positions fail unless the emulator has as many; texture coordinates are classified, failing only when the
    emulator shows fewer."""
    pos_draws = [d for d in draws if d.get("pos_nan_inf", 0) or ("pos_nan_inf" not in d and rig_of(d).get("nan_inf", 0))]
    uv_draws = [d for d in draws if d.get("uv_nan_inf", 0)]
    pos, uv, unsplit = split_counts(draws)
    base = split_counts(baseline) if baseline is not None else None
    if pos:
        if base and base[0] >= pos:
            report.add("INFO", "POS_NAN_INF_MATCHED", source, pos_draws, f"{pos} non-finite position(s), the emulator "
                       f"baseline has {base[0]}: the same fault on real hardware", port=pos, emu=base[0])
        else:
            report.add("FAIL", "POS_NAN_INF", source, pos_draws, f"{pos} vertex position(s) not finite"
                       + (f", emulator baseline {base[0]}" if base else ", no emulator baseline"), port=pos,
                       emu=base[0] if base else None)
    if uv:
        emu_uv = base[1] if base and not base[2] else None
        if emu_uv is not None and uv > emu_uv:
            report.add("FAIL", "UV_NAN_INF", source, uv_draws, f"{uv} vertices with non-finite texture coordinates, "
                       f"the emulator baseline has {emu_uv}: made on the port's CPU side", port=uv, emu=emu_uv)
        elif emu_uv is not None:
            report.add("INFO", "UV_NAN_INF_MATCHED", source, uv_draws, f"{uv} non-finite UV vertices, the emulator "
                       f"baseline has {emu_uv}: retail data", port=uv, emu=emu_uv)
        else:
            report.add("WARN", "UV_NAN_INF", source, uv_draws, f"{uv} vertices with non-finite texture coordinates "
                       "(retail data or translator: unproven without an emulator baseline)", port=uv, emu=None)
    if unsplit:
        report.add("WARN", "NAN_INF_UNSPLIT", source, [d for d in draws if d.get("nan_inf") and "pos_nan_inf" not in d],
                   f"{unsplit} draw(s) report nan_inf without the position / UV split: recapture with this kit")


def judge_rig(report, source, draws):
    """Each draw's own probes, 3D draws only; returns the skinned-draw coverage."""
    hits = {}
    candidates = evaluated = 0
    for d in draws:
        rig, mat = rig_of(d), rig_of(d).get("mat") or {}
        if not is_3d(d):
            continue
        if vertices(d) >= SKINNED_VTX and not d.get("blend", {}).get("enable"):
            candidates += 1
            evaluated += bool(mat.get("checked"))
        for field, code in (("nan_inf", "MATRIX_NAN_INF"), ("pancake", "MATRIX_PANCAKE"), ("singular", "MATRIX_SINGULAR"),
                            ("shear", "MATRIX_SHEAR"), ("inverted", "MATRIX_INVERTED")):
            if mat.get(field):
                hits.setdefault(code, []).append((d, mat[field]))
        if rig.get("coord_spike"):
            hits.setdefault("VERTEX_COORD_SPIKE", []).append((d, rig["coord_spike"]))
        total = rig.get("tri_total", 0)
        if total >= MIN_TRIS and (rig.get("tri_zero_area", 0) + rig.get("tri_sliver", 0)) / total > DEGENERATE_RATIO:
            hits.setdefault("DEGENERATE_TRIS", []).append((d, total))
    hard = {"MATRIX_NAN_INF", "MATRIX_PANCAKE", "MATRIX_SINGULAR"}
    for code, found in sorted(hits.items()):
        worst = min((rig_of(d).get("mat") or {}).get("hadamard_det_min", 1.0) for d, _ in found)
        report.add("FAIL" if code in hard else "WARN", code, source, [d for d, _ in found],
                   f"{len(found)} draw(s), {sum(v for _, v in found)} matrices or vertices", hadamard_det_min=worst)
    return {"skinned_candidates": candidates, "rig_evaluated": evaluated, "inconclusive": candidates - evaluated}


def judge_state(report, source, draws, rows):
    """Textures, constants, projection and whole frames."""
    zero = [d for d in draws if d.get("tex_zero") or any(t.get("zero") for t in d.get("textures", []) if isinstance(t, dict))]
    if zero:
        report.add("WARN", "ZERO_TEXTURE_BOUND", source, zero, f"{len(zero)} textured draw(s) read all-zero texture memory")
    consts = [d for d in draws if d.get("const_nan_inf")]
    if consts:
        report.add("WARN", "CONST_NAN_INF", source, consts, f"{sum(d['const_nan_inf'] for d in consts)} non-finite "
                   "float(s) in vertex constants the shaders read")
    proj = [d for d in draws if "proj_det" in d and is_3d(d)
            and not (isinstance(d["proj_det"], (int, float)) and math.isfinite(d["proj_det"])
                     and abs(d["proj_det"]) >= PROJ_DET_MIN)]
    if proj:
        report.add("FAIL", "CONST_PROJ_SINGULAR", source, proj, f"{len(proj)} draw(s) project with a singular or "
                   f"non-finite projection (|det| < {PROJ_DET_MIN:g})")
    frame, empty, black = [], 0, 0
    for row in rows:
        if row.get("k") == "draw" and row.get("drawn", True) is not False:
            frame.append(row)
        elif row.get("k") == "copy" and row.get("kind") == "present":
            pct = (row.get("stats") or {}).get("pct_zero", 0)
            black += pct > BLACK_PCT and any(is_3d(d) and not d.get("blend", {}).get("enable") for d in frame)
        elif row.get("k") == "present":
            empty += not frame
            frame = []
    if empty:
        report.add("WARN", "EMPTY_FRAME", source, [], f"{empty} presented frame(s) with no draw", frames=empty)
    if black:
        report.add("WARN", "FRAME_MOSTLY_BLACK", source, [], f"{black} frame(s) over {BLACK_PCT:g}% black with opaque "
                   "3D draws (lighting or material constants)", frames=black)


def judge_log(report, path):
    text = Path(path).read_text(encoding="utf-8", errors="replace")
    for ctrl, size in DISPLAY.findall(text):
        ctrl, size = int(ctrl, 16), int(size, 16)
        if not ctrl & 1 or not size:
            report.add("WARN", "HLE_DISPLAY_INCOMPLETE", path, [], f"display left with FB_R_CTRL {ctrl:08x} FB_R_SIZE "
                       f"{size:08x}: the console would show nothing or the wrong size", fb_r_ctrl=ctrl, fb_r_size=size)
            break
    refused = [int(n) for n in REFUSED.findall(text)]
    if refused:
        report.add("WARN", "HLE_ALLOC_REFUSED", path, [], f"{len(refused)} contiguous allocation(s) refused, largest "
                   f"{max(refused)} bytes: their draws never reach the GPU", refused=len(refused), largest=max(refused))


def analyse(draw_paths, log=None, baseline_path=None, strict=False):
    report, totals, coverage = Report(), [], {"skinned_candidates": 0, "rig_evaluated": 0, "inconclusive": 0}
    baseline = drawn(load_records(baseline_path)) if baseline_path else None
    for path in draw_paths:
        rows = load_records(path)
        draws = drawn(rows)
        judge_nan(report, path, draws, baseline)
        for key, value in judge_rig(report, path, draws).items():
            coverage[key] += value
        judge_state(report, path, draws, rows)
        pos, uv, unsplit = split_counts(draws)
        totals.append({"source": str(path), "draws": len(draws), "pos_nan_inf": pos, "uv_nan_inf": uv,
                       "unsplit_draws": unsplit, "rig_records": sum(bool(d.get("rig")) for d in draws)})
    if log:
        judge_log(report, log)
    report.findings.sort(key=lambda f: (-SEVERITY[f["severity"]], f["code"]))
    base = None
    if baseline is not None:
        pos, uv, unsplit = split_counts(baseline)
        base = {"source": str(baseline_path), "draws": len(baseline), "pos_nan_inf": pos,
                "uv_nan_inf": None if unsplit else uv}
    return {"schema": SCHEMA, "verdict": report.verdict(strict), "strict": strict, "inputs": totals, "baseline": base,
            "log": str(log) if log else None, "rig_coverage": coverage, "findings": report.findings}


def summary(result):
    lines = [f"cpu_gpu_invariants: {result['verdict']}"]
    for t in result["inputs"]:
        lines.append(f"  {t['source']}: {t['draws']} draws, {t['rig_records']} with rig, pos_nan_inf={t['pos_nan_inf']} "
                     f"uv_nan_inf={t['uv_nan_inf']}")
    c = result["rig_coverage"]
    lines.append(f"  skinned-size 3D draws: {c['skinned_candidates']}, matrix probe {c['rig_evaluated']}, "
                 f"inconclusive {c['inconclusive']}")
    for f in result["findings"]:
        shown = ",".join(map(str, f["draws"][:8])) + ("..." if f["count"] > 8 else "")
        lines.append(f"  {f['severity']:4} {f['code']}: {f['detail']}" + (f" (draws {shown})" if shown else ""))
    return "\n".join(lines)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--draws", action="append", required=True, help="frame.jsonl, draws.jsonl or a folder with one")
    parser.add_argument("--log", help="the run's game.log: HLE display and allocation contract")
    parser.add_argument("--baseline-draws", help="the same scene captured by the emulator helper")
    parser.add_argument("--strict", action="store_true", help="WARN fails too")
    parser.add_argument("--out", help="write the JSON here")
    args = parser.parse_args(argv)
    try:
        result = analyse(args.draws, args.log, args.baseline_draws, args.strict)
    except (OSError, ValueError) as error:
        print(f"cpu_gpu_invariants: input error: {error}", file=sys.stderr)
        return 2
    if args.out:
        Path(args.out).write_text(json.dumps(result, indent=1) + "\n", encoding="utf-8")
    print(summary(result))
    return 1 if result["verdict"] == "FAIL" else 0


if __name__ == "__main__":
    sys.exit(main())
