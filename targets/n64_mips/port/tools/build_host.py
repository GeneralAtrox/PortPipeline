"""Compile the shared port host under MSVC x64 without writing to the shared tree.
Nearest existing: port/tools/build.py - builds the Dreamcast kit on x86.
"""
import json
import shutil
import subprocess
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[4]
base = root / "port/base"
cfg = json.loads((root / "config.local.json").read_text())
sdl = Path(cfg["vcpkg"]) / "packages/sdl3_x64-windows"


def compile_in(out, commands):
    script = out / "build.cmd"
    script.write_text(
        f'@echo off\ncall "{cfg["vcvars"]}" {cfg["vcvars_args"]} >nul || exit /b 1\n'
        + "".join(f"{line} || exit /b 1\n" for line in commands))
    subprocess.run(["cmd", "/c", str(script)], cwd=out, check=True)


def build_host(out, extra=""):
    host = out / "host"
    host.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(sdl / "bin/SDL3.dll", out / "SDL3.dll")
    flags = f'/nologo /MP4 /c /W4 /WX /O2 /utf-8 {extra} /I"{base}" /I"{sdl / "include"}"'
    cpp = "/EHsc /std:c++20 /permissive- /DNOMINMAX /DWIN32_LEAN_AND_MEAN /Dport_find_image=n64_find_image"
    compile_in(host, [
        f'cl {flags} /std:c11 /fp:strict "{base}/*.c"',
        f'cl {flags} {cpp} "{base}/*.cpp" "{base}/third_party/*.cpp"',
        'lib /nologo /out:host.lib *.obj',
    ])


if __name__ == "__main__":
    build_host(Path(sys.argv[1]).resolve())
