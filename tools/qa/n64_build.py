"""Build each N64 manifest's QA executables from the current kit, reusing its compiled guest.

The QA build adds the Gate 5B boundary probe and state hash; --asan also puts the runtime and
host under AddressSanitizer for the save randomiser. Integration folders are only read.

Nearest existing: targets/n64_mips/port/tools/gen_n64.py - builds one cartridge; this drives it
over the QA manifests with one shared host library per variant.
"""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.sync_installed_games import GAMES

BUILDS = ROOT / ".work/qa-builds/n64"
KIT = ROOT / "targets/n64_mips/port/tools"


def folder(slug, asan=False):
    return BUILDS / (slug + ("-asan" if asan else ""))


def build(game, asan=False, timeout=900):
    source = GAMES / game["folder"]
    out = folder(game["game"], asan)
    (out / "native").mkdir(parents=True, exist_ok=True)
    (out / "host").mkdir(exist_ok=True)
    shutil.copyfile(source / "native/guest.lib", out / "native/guest.lib")
    shared = folder("_host", asan)
    command = [sys.executable, KIT / "gen_n64.py", source / "cart.z64", "--out", out,
               "--asan" if asan else "--qa"]
    if (shared / "host.lib").is_file():
        for name, dest in (("host.lib", out / "host/host.lib"), ("SDL3.dll", out / "SDL3.dll")):
            shutil.copyfile(shared / name, dest)
    else:
        command.append("--host")
    with (out / "build.log").open("w") as log:
        subprocess.run(list(map(str, command)), cwd=ROOT, stdout=log, stderr=subprocess.STDOUT,
                       timeout=timeout, check=True)
    if not (shared / "host.lib").is_file():
        shared.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(out / "host/host.lib", shared / "host.lib")
        shutil.copyfile(out / "SDL3.dll", shared / "SDL3.dll")
    return out / "n64_run.exe"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", default="all", help="manifest stem in tests/qa_scenes")
    parser.add_argument("--asan", action="store_true")
    parser.add_argument("--fresh", action="store_true", help="rebuild the shared host library")
    args = parser.parse_args()
    if args.fresh:
        shutil.rmtree(folder("_host", args.asan), ignore_errors=True)
    for path in sorted((ROOT / "tests/qa_scenes").glob("*.json")):
        game = json.loads(path.read_text(encoding="utf-8"))
        if game["console"] == "n64" and args.game in ("all", path.stem):
            print(build(game, args.asan), flush=True)


if __name__ == "__main__":
    main()
