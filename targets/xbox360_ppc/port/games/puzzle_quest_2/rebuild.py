"""Rebuild the Puzzle Quest 2 host against the verified local guest archive.

Nearest existing: sync_installed_games.xbox360 uses the first five titles' ff5
response files. This integration keeps its own archive and incremental objects.
"""
from pathlib import Path
import os
import subprocess as sp
import sys


def prepare(game, out, *, workspace="pq2", config=None):
    kit = Path(__file__).resolve().parents[3]
    root = kit.parents[1]
    port = config or game / "port"
    build = game / ".work" / workspace / "build"
    base = root / "port/base"
    runtime = kit / "port/runtime"
    sdl = build / "vcpkg_installed/x64-windows"
    includes = [kit / "runtime", runtime, port, base, sdl / "include", out]
    sys.path.insert(0, str(kit / "tools"))
    sys.path.insert(0, str(kit / "port/tools"))
    import xb_closure
    try:
        xb_closure.validate_archive(build, build.parent / "ws", out / "direct_calls.json")
    except ValueError as exc:
        raise SystemExit(str(exc)) from exc
    import xex   # setup's retail key (x360_setup.c) beside the objects: build output, never committed
    if not xex.write_key_header(out / "xb_retail_key.h"):
        raise SystemExit("no Xbox 360 retail key (config.local.json xex_retail_key): setup could not read the package")
    jobs = min(20, max(6, (os.cpu_count() or 8) - 4))
    flags = ["/nologo", "/c", "/fp:strict", f"/MP{jobs}", "/DTC_PORT", "/DTC_FMA_FUSED=1",
             "/std:c++20", "/EHsc", "/permissive-", "/utf-8", "/DNOMINMAX",
             "/DWIN32_LEAN_AND_MEAN", "/W4", "/WX", "/D_CRT_SECURE_NO_WARNINGS",
             "/external:anglebrackets", "/external:W0", *[f'/I"{path}"' for path in includes]]
    host = [*base.glob("*.c"), *base.glob("*.cpp"), base / "third_party/imgui_build.cpp",
            kit / "runtime/tc_ppc.c", *runtime.glob("*.c")]
    host.extend(build / "gen" / name for name in ("scene_map.c", "tables.c", "shaders.c"))
    hot = {"xb_gpu", "xb_d3d", "xb_vconv"}
    for opt in ("O1", "O2"):
        files = [f'"{src}"' for src in host if (src.stem in hot) == (opt == "O2")]
        (out / f"{opt}.rsp").write_text("\n".join([*flags, "/" + opt, *files]))
    libraries = "user32 gdi32 winmm kernel32 shell32 advapi32 ole32 d3d11 dxgi dxguid comctl32 bcrypt dbghelp ws2_32"
    link = ["/nologo", "/WX", "/LARGEADDRESSAWARE", "/STACK:67108864", "/OUT:xbox_run.exe",
            "/MAP:xbox_run.map", *[name + ".lib" for name in libraries.split()],
            f'"{sdl / "lib/SDL3.lib"}"', *[src.stem + ".obj" for src in host],
            f'"{build / "obj/shader_dxbc.obj"}"', f'"{build / "campaign.lib"}"']
    # Later indirect targets are separate objects until the next archive rebuild.
    for row in (build / "fast-link.rsp").read_text().splitlines():
        if row.startswith("obj/fn_") and row.endswith(".obj"):
            link.append(f'"{build / row}"')
    (out / "link.rsp").write_text("\n".join(link))
    vc = Path(os.environ["ProgramFiles"]) / "Microsoft Visual Studio/2022/Community/VC/Auxiliary/Build/vcvars64.bat"
    script = out / "make.cmd"
    script.write_text(f'@echo off\ncall "{vc}" 10.0.28000.0 -vcvars_ver=14.44 || exit /b 1\n'
                      'cl @O1.rsp || exit /b 2\ncl @O2.rsp || exit /b 2\nlink @link.rsp || exit /b 3\n')
    return script


def rebuild(game, out, **options):
    script = prepare(game, out, **options)
    sp.run(["cmd.exe", "/d", "/c", str(script)], cwd=out, check=True)


if __name__ == "__main__":
    rebuild(Path(sys.argv[1]).resolve(), Path.cwd())
