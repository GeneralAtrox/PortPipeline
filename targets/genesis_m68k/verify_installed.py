"""Verify every regional executable, ROM and SDL DLL in a Genesis runtime.

Nearest existing: build_host.py builds regional executables without checking deployed files.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]
INPUTS = ["port/base", "targets/genesis_m68k", "port/saturn/sat_m68k*",
          "port/tools/nativiser_timing.py", "port/tools/native_c_manifest.py"]


def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def git(*args):
    return subprocess.check_output(["git", *args], cwd=ROOT)


def stamp():
    tree = hashlib.sha256()
    for name in git("ls-files", "-z", "--", *INPUTS).split(b"\0"):
        if name:
            tree.update(name + b"\0")
            tree.update(bytes.fromhex(sha(ROOT / name.decode())))
    return {"git_commit": git("rev-parse", "HEAD").decode().strip(),
            "dirty": bool(git("status", "--porcelain", "--", *INPUTS)),
            "source_hash": tree.hexdigest()}


def verify(runtime, roms):
    current = stamp()
    if current["dirty"]:
        raise ValueError("uncommitted build inputs")
    manifest = json.loads((runtime / "manifest.json").read_text(encoding="utf-8"))
    if manifest["build"] != current or manifest["sdl_sha256"] != sha(runtime / "SDL3.dll"):
        raise ValueError("stale source, commit or SDL3.dll")
    regions = manifest["regions"]
    actual = {p.name for p in runtime.glob("*.exe")}
    if not regions or actual != {r + "play.exe" for r in regions}:
        raise ValueError("missing or unverified executable")
    for region, entry in regions.items():
        if region not in ("USA", "Europe", "Japan"):
            raise ValueError("unexpected region")
        exe = runtime / (region + "play.exe")
        if sha(exe) != entry["exe_sha256"] or sha(roms / (region + ".md")) != entry["rom_sha256"]:
            raise ValueError(f"{region} executable or ROM mismatch")
        version = subprocess.check_output([exe, "--headless", "--no-dialog", "--version-json"],
                                          timeout=5, cwd=runtime)
        if json.loads(version) != current:
            raise ValueError(f"{region} executable stamp mismatch")
    return current


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runtime", type=Path)
    parser.add_argument("--roms", type=Path)
    parser.add_argument("--live-dumps", type=Path, help="Sonic 3 PAL scene dump archive")
    parser.add_argument("--live-out", type=Path, help="new directory for Sonic 3 live checks")
    args = parser.parse_args()
    if bool(args.live_dumps) != bool(args.live_out):
        parser.error("specify --live-dumps and --live-out together")
    path = args.runtime.resolve()
    roms = (args.roms or path.parent / "roms").resolve()
    print("PASS", path, verify(path, roms))
    if args.live_dumps:
        from verify_sonic3_live import capture, check
        out = args.live_out.resolve()
        capture(path/"Europeplay.exe", roms/"Europe.md", args.live_dumps.resolve(), out)
        check(out)
