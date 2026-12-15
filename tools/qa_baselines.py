"""Import independent emulator/golden captures and verify their identity before scoring.

Nearest existing: port/tools/emu_capture.py - captures frames but does not bind audio
and a particular console, scene and tick to a sweep reference.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
SCENES = ROOT / "tests/qa_scenes"
BASELINES = ROOT / ".work/qa-baselines"


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def capture(folder, source, frame, audio=None, image=None, extra=None):
    """Copy already aligned captures. Never bless the last sweep automatically."""
    if not source.strip() or not (audio or image):
        raise ValueError("supply provenance and at least one original capture")
    files = {}
    folder.mkdir(parents=True, exist_ok=False)
    for kind, path in (("audio", audio), ("image", image)):
        if path:
            dest = folder / (kind + path.suffix.lower())
            shutil.copyfile(path, dest)
            files[kind] = dict(file=dest.name, sha256=digest(dest))
    info = dict(source=source, frame=frame, files=files)
    if extra:
        info["reference"] = extra
    (folder / "provenance.json").write_text(json.dumps(info, indent=2), encoding="utf-8")


def attach(folder, **second):
    """Add a second emulator's captures (parallel_image, parallel_audio) to an existing reference."""
    path = folder / "provenance.json"
    info = json.loads(path.read_text(encoding="utf-8"))
    for kind, src in second.items():
        if src:
            dest = folder / (kind + src.suffix.lower())
            shutil.copyfile(src, dest)
            info["files"][kind] = dict(file=dest.name, sha256=digest(dest))
    path.write_text(json.dumps(info, indent=2), encoding="utf-8")


def load(folder, frame):
    if not folder.exists():
        return {}
    info = json.loads((folder / "provenance.json").read_text(encoding="utf-8"))
    if not info["source"] or info["frame"] != frame or not info["files"]:
        raise ValueError(f"wrong or empty reference at {folder}")
    result = {"source": info["source"], "reference": info.get("reference", {})}
    for kind, record in info["files"].items():
        path = folder / record["file"]
        if digest(path) != record["sha256"]:
            raise ValueError(f"changed reference {path}")
        result[kind] = path
    return result


def compare(image, reference):
    from port.tools.motion_check import differs, load as pixels
    a, b = pixels(image), pixels(reference)
    if a.shape != b.shape:
        raise ValueError(f"reference size differs {a.shape} vs {b.shape}")
    return float(100*np.mean(differs(a, b)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", required=True)
    parser.add_argument("--scene", required=True)
    parser.add_argument("--source", required=True, help="emulator/version or golden provenance")
    parser.add_argument("--image", type=Path)
    parser.add_argument("--audio", type=Path)
    parser.add_argument("--parallel-image", type=Path, help="ParaLLEl-N64 capture, for the two-emulator gate")
    parser.add_argument("--parallel-audio", type=Path)
    parser.add_argument("--root", default=BASELINES, type=Path)
    args = parser.parse_args()
    game = json.loads((SCENES / f"{args.game}.json").read_text(encoding="utf-8"))
    scene = next(s for s in game["scenes"] if s["id"] == args.scene)
    folder = args.root / game["console"] / game["game"] / scene["id"]
    if args.image or args.audio or not folder.exists():
        capture(folder, args.source, scene["frame"], args.audio, args.image)
    attach(folder, parallel_image=args.parallel_image, parallel_audio=args.parallel_audio)
