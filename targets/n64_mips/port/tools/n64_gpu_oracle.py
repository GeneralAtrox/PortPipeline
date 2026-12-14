"""Compare an N64 task replay on D3D11 with scalar triangle rasterization.
Nearest existing: port/tools/frame_capture_view.py - displays records without rendering them.
"""
import argparse
import json
import subprocess
from pathlib import Path

import numpy as np
from PIL import Image


def pixels(path):
    with Image.open(path) as image:
        return np.asarray(image.convert("RGB"), dtype=np.int16)


def comparison(reference, candidate):
    if reference.shape != candidate.shape:
        return {"accepted": False, "error": "wrong dimensions"}
    delta = np.abs(reference - candidate)
    good = np.max(delta, axis=2) <= 3
    return {"accepted": bool(good.mean() >= 0.99 and reference.std() > 1),
            "within_three": float(good.mean()), "mean_absolute_error": float(delta.mean())}


def run(exe, capture, warp):
    exe, capture = exe.resolve(), capture.resolve()
    tag = "warp" if warp else "device"
    gpu = capture.with_suffix(f".{tag}.png")
    ref = capture.with_suffix(".cpu.png")
    args = [exe, "--headless", "--volatile", "--replay-task", capture,
            "--size", "640x480", "--png", gpu, "--ref", ref]
    if warp:
        args.append("--warp")
    subprocess.run(args, cwd=exe.parent, check=True)
    a, b = pixels(ref), pixels(gpu)
    controls = [np.zeros_like(a), np.roll(a, 8, axis=0), a[:, ::-1], a[:-1],
                np.where(a > 127, a - 4, a + 4)]
    accepted = sum(comparison(a, bad)["accepted"] for bad in controls)
    report = dict(comparison(a, b), renderer=tag, capture=capture.name,
                  controls=len(controls), wrong_accepted=accepted)
    text = json.dumps(report, indent=2)
    capture.with_suffix(f".{tag}.json").write_text(text + "\n")
    print(text)
    return report["accepted"] and not accepted


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("exe", type=Path)
    p.add_argument("capture", type=Path)
    p.add_argument("--warp", action="store_true")
    opts = p.parse_args()
    raise SystemExit(0 if run(opts.exe, opts.capture, opts.warp) else 1)
