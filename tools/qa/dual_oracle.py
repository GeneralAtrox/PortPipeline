"""Judge an N64 port against two emulators, ares-64 and ParaLLEl-N64, for one frame or recording.

PASS: the port agrees with both. CONFIRMED_PORT_BUG: the emulators agree and the port matches
neither. SINGLE_EMU_QUIRK: it agrees with one emulator only. ORACLE_DISPUTED: the emulators
disagree and the port matches neither. A black picture or silent recording is no evidence while
the other emulator shows or plays something.

Nearest existing: tools/qa_gates.py - scores a port against one reference, with no vote.
"""
import argparse
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
from tools import qa_ares
from tools.qa.n64_parallel import compare_audio

# Full frames. Two correct renderers differ by resampling and brightness, so a close structure
# (ssim_near) is allowed more MAE. Scenes with their own limits pass them in.
VISUAL = dict(mae_max=12.0, ssim_min=0.60, mae_near=16.0, ssim_near=0.90)
# The RMS limit is qa_gates' own; length allows the emulators' other load times and 59.94 Hz.
AUDIO = dict(rms_db=2.5, length_pct=1.0, length_s=0.025, silent_dbfs=-70.0)


def black(path):
    """Under 0.5% of the picture is brighter than near-black."""
    return float((qa_ares.raster(path).max(axis=2) > 8).mean()) < 0.005


def frames_agree(a, b, limits):
    metrics = qa_ares.score(a, b)
    mae, ssim = metrics["rgb_mae"], metrics["luma_ssim"]
    dark = black(a), black(b)
    if any(dark):  # black matches black only, however small the numbers look
        return all(dark), metrics
    near = mae <= limits["mae_near"] and ssim >= limits["ssim_near"]
    return near or mae <= limits["mae_max"] and ssim >= limits["ssim_min"], metrics


def sounds_agree(a, b, limits):
    metrics = compare_audio(a, b)
    silent = [metrics[k] < limits["silent_dbfs"] for k in ("rms_dbfs", "rms_dbfs_ref")]
    length = abs(metrics["seconds"] - metrics["seconds_ref"])
    agree = length <= metrics["seconds_ref"] * limits["length_pct"] / 100 + limits["length_s"]
    if any(silent):
        return agree and all(silent), metrics
    levels = [metrics["rms_delta_db"], *metrics["channel_delta_db"]]
    return agree and max(map(abs, levels)) <= limits["rms_db"], metrics


def verdict(with_ares, with_parallel, emulators):
    """The vote, from the three pairwise agreements."""
    if with_ares and with_parallel:
        return "PASS"
    if with_ares or with_parallel:
        return "SINGLE_EMU_QUIRK"
    return "CONFIRMED_PORT_BUG" if emulators else "ORACLE_DISPUTED"


def classify(port, ares, parallel, kind=None, limits=None):
    """kind "visual" (PNGs) or "audio" (WAVs), from the port file's suffix when not given."""
    kind = kind or ("audio" if str(port).lower().endswith((".wav", ".pcm")) else "visual")
    agree, defaults = (sounds_agree, AUDIO) if kind == "audio" else (frames_agree, VISUAL)
    limits = dict(defaults, **(limits or {}))
    pairs = dict(port_ares=agree(port, ares, limits), port_parallel=agree(port, parallel, limits),
                 ares_parallel=agree(ares, parallel, limits))
    # A dead emulator beside a live one cannot back the port, even a port that is dead the same way.
    if kind == "audio":
        both = pairs["ares_parallel"][1]
        dead = [both[k] < limits["silent_dbfs"] for k in ("rms_dbfs", "rms_dbfs_ref")]
    else:
        dead = [black(ares), black(parallel)]
    if any(dead) and not all(dead):
        name = "port_ares" if dead[0] else "port_parallel"
        pairs[name] = False, pairs[name][1]
    status = verdict(*(ok for ok, _ in pairs.values()))
    notes = []
    if status == "SINGLE_EMU_QUIRK":
        other = "ParaLLEl-N64" if pairs["port_ares"][0] else "ares-64"
        notes.append(f"the port does not match {other}"
                     + ("; the emulators agree within limits, so this is borderline" if pairs["ares_parallel"][0] else ""))
    if kind == "visual":
        notes += [f"{name} frame is black" for name, path in
                  (("port", port), ("ares-64", ares), ("ParaLLEl-N64", parallel)) if black(path)]
    return dict(status=status, kind=kind, notes=notes, limits=limits,
                pairs={name: dict(metrics, agree=bool(ok)) for name, (ok, metrics) in pairs.items()})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True, help="the port's PNG or WAV")
    parser.add_argument("--ares", required=True, help="the ares-64 capture of the same moment")
    parser.add_argument("--parallel", required=True, help="the ParaLLEl-N64 capture of the same moment")
    parser.add_argument("--kind", choices=("visual", "audio"))
    parser.add_argument("--limits", type=json.loads, help='JSON overrides, such as {"mae_max": 8}')
    args = parser.parse_args()
    result = classify(args.port, args.ares, args.parallel, args.kind, args.limits)
    print(json.dumps(result, indent=1))
    # A quirk is not a pass: it stays visible to whoever runs the check.
    raise SystemExit({"PASS": 0, "SINGLE_EMU_QUIRK": 3}.get(result["status"], 1))


if __name__ == "__main__":
    main()
