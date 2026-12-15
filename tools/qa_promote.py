"""Promote a local F9 dump without executing commands embedded in the dump.

Nearest existing: scene_dump_states.py - finds disposable states but does not
preserve regression inputs or register the scene.
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.qa_baselines import SCENES, digest


def promote(dump, game, name, fast=False, world=False, manifests=SCENES, console=None,
            seed_state=None, seed_saves=None):
    """seed_state: the state a recording starts from, when it does not start at boot."""
    if not all(re.fullmatch(r"[A-Za-z0-9_-]+", key) for key in (name, game)):
        raise ValueError("invalid game or scene id")
    path = manifests / f"{game}.json"
    if path.exists():
        manifest = json.loads(path.read_text(encoding="utf-8"))
    elif console:
        manifest = dict(game=game, console=console, scenes=[])
    else:
        raise ValueError("supply --console for a new game")
    if any(s["id"] == name for s in manifest["scenes"]):
        raise ValueError(f"duplicate scene {name}")
    data = json.loads(dump.read_text(encoding="utf-8-sig"))
    scene = data["scene"]
    frame = int(scene.get("frame") or scene["vblank"])
    row = dict(id=name, fast=fast, world=world, frame=frame, vblank=int(scene["vblank"]))
    files = {"replay": dump.with_suffix(".ptrec"), "state": dump.with_suffix(".state")}
    inputs = {k: p for k, p in files.items() if p.is_file() and p.stat().st_size}
    if not inputs:
        raise ValueError("no sibling recording or state")
    # A dump's original path can be rotated away. Store the immutable bytes
    # outside Git, referenced by a portable relative path and a digest.
    folder = ROOT / ".work/qa-inputs" / game / name
    folder.mkdir(parents=True, exist_ok=False)
    for key, src in dict(inputs, dump=dump).items():
        dest = folder / src.name
        shutil.copyfile(src, dest)
        row[key] = dest.relative_to(ROOT).as_posix()
        row[key+"_sha256"] = digest(dest)
    if seed_state:
        dest = folder / "start.state"
        shutil.copyfile(seed_state, dest)
        row["seed_state"] = dest.relative_to(ROOT).as_posix()
        row["seed_state_sha256"] = digest(dest)
    if seed_saves:
        shutil.copytree(seed_saves, folder / "saves")
        row["seed_saves"] = (folder / "saves").relative_to(ROOT).as_posix()
    manifest["scenes"].append(row)
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(".json.tmp")
    tmp.write_text(json.dumps(manifest, indent=2, ensure_ascii=False)+"\n", encoding="utf-8")
    tmp.replace(path)
    return row


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("dump", type=Path)
    ap.add_argument("--game", required=True)
    ap.add_argument("--scene")
    ap.add_argument("--console", choices=("xbox", "gamecube", "dreamcast", "saturn", "n64"))
    ap.add_argument("--fast", action="store_true")
    ap.add_argument("--world", action="store_true")
    args = ap.parse_args()
    print(json.dumps(promote(args.dump, args.game, args.scene or args.dump.stem,
                             args.fast, args.world, console=args.console), indent=2))


if __name__ == "__main__":
    main()
