"""ares-64 as the external Gate 2A ground truth for N64 scenes.

Finds ares-64 (config.local.json "ares": its ares.exe or folder, else EMULATOR_ROOT/ares-64),
replays a scene's pad route in its headless Angrylion runner and blesses the paired VI with
qa_baselines. Gate 2A then scores the port's frame against that capture by RGB MAE and luma
SSIM at 320x240. An RDP or GBI bug cannot pass by agreeing with the port's own scalar
renderer (n64_rdp_ref.c), and a baseline from any other source fails the gate.

Nearest existing: port/tools/emu_capture.py - drives Flycast for Dreamcast frames, without
N64 pad routes, VI pairing or perceptual scoring.
"""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
from core import toolcfg
from tools import qa_baselines

SCRIPT = ROOT / "tools/ares_replay.js"
# One Angrylion worker first: the build's output does not depend on thread timing.
RUNNERS = ("ares-serial.exe", "ares-test.exe")
SIZE = (320, 240)


def locate(cfg=None):
    cfg = toolcfg.load(ROOT) if cfg is None else cfg
    value = cfg.get("ares")
    if not value and os.getenv("EMULATOR_ROOT"):
        value = Path(os.environ["EMULATOR_ROOT"]) / "ares-64"
    if not value:
        raise FileNotFoundError('ares-64 not configured: set "ares" in config.local.json '
                                "(its ares.exe or folder) or EMULATOR_ROOT")
    path = Path(value)
    root = next((p for p in (path, *path.parents) if (p/"headless/test-runner").is_dir()), None)
    runner = root and next((root/"headless/test-runner"/n for n in RUNNERS
                            if (root/"headless/test-runner"/n).is_file()), None)
    if not runner:
        raise FileNotFoundError(f"no ares-64 headless runner ({' or '.join(RUNNERS)}) for {path}")
    desktop = path if path.suffix.lower() == ".exe" else root/"build/desktop-ui/rundir/ares.exe"
    return dict(root=root, runner=runner, desktop=desktop if desktop.is_file() else None)


def revision(root):
    try:
        return subprocess.run(["git", "-C", str(root), "rev-parse", "HEAD"], capture_output=True,
                              text=True, timeout=30).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return ""


def route(pads):
    out = []
    for pad in pads:
        a, b, mask = re.fullmatch(r"(\d+)-(\d+):([0-9a-fA-F]+)", pad).groups()
        out.append([int(a), int(b), int(mask, 16)])
    return out


def pads_for(game, scene):
    return scene.get("pads", game.get("pads", []))


def loadable(rom, folder):
    """ares-64 takes a game code starting with C for a 64DD disk (Ocarina of Time is CZL).
    Give it a scratch copy coded N; the header is outside the boot checksum."""
    data = bytearray(Path(rom).read_bytes())
    if data[0x3b:0x3c] != b"C":
        return rom
    data[0x3b] = ord("N")
    copy = folder / "cart-ares.z64"
    copy.write_bytes(data)
    return copy


def capture(game, scenes, rom, out, timeout=1500):
    """Run ares once per distinct pad route. Returns (emulator, {scene id: (PNG, WAV or None)})."""
    ares = locate()
    groups = []
    for scene in sorted(scenes, key=lambda s: s["ares"]["frame"]):
        key, start = json.dumps(pads_for(game, scene)), scene["ares"]["frame"]-scene.get("audio_window", 0)
        # One recording at a time: audio windows that overlap need their own run.
        group = next((g for k, g in groups if k == key and ("audio_window" not in scene or all(
            s["ares"]["frame"] <= start for s in g if "audio_window" in s))), None)
        if group is None:
            groups.append((key, group := []))
        group.append(scene)
    shots = {}
    for i, (key, group) in enumerate(groups):
        folder = out / f"route{i}"
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir(parents=True)
        vis = sorted({s["ares"]["frame"] for s in group})
        windows = sorted({(s["ares"]["frame"]-s["audio_window"], s["ares"]["frame"])
                          for s in group if "audio_window" in s})
        args = [str(ares["runner"]), str(SCRIPT), str(loadable(rom, folder)), "ares",
                json.dumps(route(json.loads(key)), separators=(",", ":")),
                json.dumps(vis, separators=(",", ":")), json.dumps(windows, separators=(",", ":")),
                "--timeout", str(timeout)]
        env = dict(os.environ, TEMP=str(folder), TMP=str(folder))
        with (folder/"log.txt").open("w") as log:
            subprocess.run(args, cwd=folder, env=env, stdout=log, stderr=subprocess.STDOUT,
                           timeout=timeout+120, check=True,
                           creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        for scene in group:
            png = folder / f"ares-{scene['ares']['frame']}.png"
            wav = folder / f"ares-{scene['ares']['frame']}.wav" if "audio_window" in scene else None
            if not scene["ares"].get("image", True):
                png = None
            for path in filter(None, (png, wav)):
                if not path.is_file():
                    raise FileNotFoundError(f"ares did not save {path.name}, see {folder/'log.txt'}")
            shots[scene["id"]] = png, wav
    return ares, shots


def bless(game, scenes, force=False, root=qa_baselines.BASELINES, out=ROOT/".work/qa-ares"):
    from tools.qa_sweep import resolve
    rom = resolve(game)["source"]
    ares, shots = capture(game, scenes, rom, out/game["game"])
    commit = revision(ares["root"])
    info = dict(emulator="ares-64", renderer="angrylion", commit=commit, runner=ares["runner"].name,
                runner_sha256=qa_baselines.digest(ares["runner"]),
                desktop_sha256=ares["desktop"] and qa_baselines.digest(ares["desktop"]),
                script_sha256=qa_baselines.digest(SCRIPT), rom_sha256=qa_baselines.digest(rom))
    for scene in scenes:
        folder = root / game["console"] / game["game"] / scene["id"]
        if folder.exists():
            if not force:
                print(f"{scene['id']}: kept existing {folder} (use --force)")
                continue
            shutil.rmtree(folder)
        extra = dict(info, ares_frame=scene["ares"]["frame"], pads=pads_for(game, scene),
                     audio_window=scene.get("audio_window"))
        png, wav = shots[scene["id"]]
        qa_baselines.capture(folder, f"ares-64 {commit[:12]} angrylion {ares['runner'].name}",
                             scene["frame"], audio=wav, image=png, extra=extra)
        print(f"{scene['id']}: ares VI {scene['ares']['frame']} -> {folder}")


def raster(path):
    """Area-average to 320x240 RGB. ares saves 640x240 fields, the port 640x480 frames."""
    a = np.asarray(Image.open(path).convert("RGB"), dtype="f8")
    h, w = a.shape[:2]
    if h % SIZE[1] or w % SIZE[0]:
        raise ValueError(f"{path}: {w}x{h} is not a multiple of {SIZE[0]}x{SIZE[1]}")
    return a.reshape(SIZE[1], h//SIZE[1], SIZE[0], w//SIZE[0], 3).mean(axis=(1, 3))


def blur(x):
    k = np.exp(-np.arange(-5, 6)**2/(2*1.5**2))
    k /= k.sum()
    x = np.pad(x, 5, mode="reflect")
    x = np.apply_along_axis(lambda v: np.convolve(v, k, "valid"), 0, x)
    return np.apply_along_axis(lambda v: np.convolve(v, k, "valid"), 1, x)


def score(native, reference):
    """RGB MAE and luma SSIM (11x11 Gaussian, sigma 1.5) on 0-255 samples."""
    a, b = raster(reference), raster(native)
    weights = np.array([.2126, .7152, .0722])
    x, y = a @ weights, b @ weights
    mx, my = blur(x), blur(y)
    vx, vy, cxy = blur(x*x)-mx*mx, blur(y*y)-my*my, blur(x*y)-mx*my
    ssim = (2*mx*my+6.5025)*(2*cxy+58.5225)/((mx*mx+my*my+6.5025)*(vx+vy+58.5225))
    return dict(rgb_mae=round(float(np.abs(a-b).mean()), 3), luma_ssim=round(float(ssim[5:-5, 5:-5].mean()), 4))


def parity(scene, ref, shot):
    """(metrics, issues, missing) for N64 Gate 2A."""
    spec = scene.get("ares")
    if not spec or not spec.get("image", True):
        return {}, [], [scene.get("no_reference", "no ares-64 pairing in the scene manifest")]
    if "image" not in ref:
        return {}, [], ["no ares-64 reference; bless it with tools/qa_ares.py"]
    info = ref.get("reference", {})
    if info.get("emulator") != "ares-64":
        return dict(source=ref["source"]), ["N64 reference is not an ares-64 capture"], []
    if info.get("ares_frame") != spec["frame"]:
        return dict(source=ref["source"]), ["ares-64 reference is for another VI; bless again"], []
    metrics = dict(score(shot, ref["image"]), source=ref["source"], ares_frame=spec["frame"],
                   mae_max=spec["mae_max"], ssim_min=spec["ssim_min"])
    issues = []
    if metrics["rgb_mae"] > spec["mae_max"]:
        issues.append("RGB MAE vs ares-64 above limit")
    if metrics["luma_ssim"] < spec["ssim_min"]:
        issues.append("luma SSIM vs ares-64 below limit")
    return metrics, issues, []


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", required=True, help="manifest stem in tests/qa_scenes")
    parser.add_argument("--scene")
    parser.add_argument("--tier", choices=("fast", "full"), default="full")
    parser.add_argument("--force", action="store_true", help="replace existing baselines")
    parser.add_argument("--root", type=Path, default=qa_baselines.BASELINES)
    args = parser.parse_args()
    game = json.loads((qa_baselines.SCENES/f"{args.game}.json").read_text(encoding="utf-8"))
    scenes = [s for s in game["scenes"] if "ares" in s and args.scene in (None, s["id"])
              and (args.tier == "full" or s.get("fast"))]
    if not scenes:
        parser.error("no scenes with an ares pairing")
    bless(game, scenes, args.force, args.root)


if __name__ == "__main__":
    main()
