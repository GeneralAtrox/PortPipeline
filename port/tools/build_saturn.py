"""Builds a Saturn port: the kit (port/saturn/*.c) and the generator's output for one game into one 32-bit exe.

Nearest existing: build.py - it drives CMake + vcpkg for the Dreamcast kit (SDL3, D3D11, the PVR layers); the Saturn
kit so far is plain C against the Windows API, so this calls cl directly (/fp:strict /W4 /WX, 32-bit). It joins build.py
when the Saturn video and audio need SDL3.

  build_saturn.py --gen OUTDIR_OF_gen_saturn --exe PATH [--check] [--asan] [--o1] [--pgo gen|use] [--game-src DIR] [--extra-src FILE ...]
  (--check: compile the kit files only, no link)

The play build uses /O2 and enables whole-program optimisation (/GL, link /LTCG) for the MSVC units. /fp:strict keeps every float operation and its order, so the frames and
the audio are the same bit for bit as the judge's /O1 (proven by replay on each game, docs/RUNTIME_TARGET.md). --o1, or
DP_SAT_O1=1, builds with the judge's /O1 alone: the answer key such a replay compares against. --pgo gen links an
instrumented exe (game.pgd beside it, pgort140.dll copied there) to train on a replay; --pgo use links with what it learnt.

A game with "sound_cpu": true runs its sound driver on the kit's 68000. With no translated blocks that is the interpreter;
to give it them, record one or more replays (env DP_M68K_PCS=PREFIX on the game's exe, headless: PREFIX.pcs and PREFIX.ram),
then write the C file into the game's --game-src folder:

  py -3.12 tools/m68k_translate.py --rec PREFIX [--rec PREFIX2 ...] --out GAME_SRC/<game>_m68k_native.c

Nothing else: every .c file of --game-src is compiled, and the file's table takes the place of the kit's empty one
(sat_m68k.c). It may also sit elsewhere and be named with --extra-src. A build without one says so; DP_M68K_NATIVE=0 in the
environment runs the interpreter with it, the answer key.

--guest-compiler auto|msvc|clang-cl: what compiles the translations (the chunks, the table, txextra.c). auto (default)
prefers clang-cl on PATH or in Visual Studio. The host and linker stay MSVC. --asan, --o1 (the answer key) and --pgo are cl's: auto leaves them to it.

--asan, or DP_ASAN=1 in the environment (a game's own builder calls this unchanged): AddressSanitizer, as build.py --asan
(MSVC /fsanitize=address), with its runtime dll copied beside the exe.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import os
import pathlib
import re
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
KIT = HERE.parent / "saturn"
PIPELINE = HERE.parent.parent
TC_RT = PIPELINE / "targets" / "saturn_sh2" / "runtime"
sys.path.insert(0, str(HERE))
import sat_native_c  # noqa: E402
import exe_version  # noqa: E402
import game_config  # noqa: E402

FLAGS = ["/nologo", "/O1", "/fp:strict", "/W4", "/WX", "/MT", "/GS-", "/D_CRT_SECURE_NO_WARNINGS",
         "/DTC_ARGS_NO_FR"]  # tc_rt.h TcArgs without the float registers the SH-2 does not have
GUEST_CLANG = ["-m32", "/arch:SSE2", "-Xclang", "-ffp-contract=off", "/clang:-fno-strict-aliasing", "/clang:-fwrapv",  # with FLAGS at /O2; then
               # what the translator writes on purpose (core/ccdriver.py leaves the judge's clang the same) and a table row's unused last fields
               "-Wno-self-assign", "-Wno-unused-function", "-Wno-unused-but-set-variable", "-Wno-parentheses-equality",
               "-Wno-tautological-compare", "-Wno-missing-field-initializers"]
KITLIBS = ["user32.lib", "gdi32.lib", "winmm.lib", "kernel32.lib", "shell32.lib", "advapi32.lib", "ole32.lib", "d3d11.lib", "dxgi.lib", "dxguid.lib", "dbghelp.lib",
           "comctl32.lib", "bcrypt.lib"]
BASE = HERE.parent / "base"
CXX_FLAGS = ["/std:c++20", "/EHsc", "/permissive-", "/utf-8", "/DNOMINMAX", "/DWIN32_LEAN_AND_MEAN"]


def sdl3(exe, triplet="x86-windows"):
    """The SDL3 for the base (headers, import library, dll), installed by vcpkg beside the exe; None if vcpkg is missing."""
    root = exe.parent / "vcpkg_installed" / triplet
    if not (root / "lib" / "SDL3.lib").is_file():
        vcpkg = game_config.vcpkg_root()
        if not vcpkg:
            sys.exit("no vcpkg for SDL3 (the port base needs it): set VCPKG_ROOT, or \"vcpkg\" in PortPipeline/config.local.json")
        r = subprocess.run([str(vcpkg / "vcpkg.exe"), "install", "--triplet", triplet, "--x-manifest-root=" + str(HERE.parent),
                            "--x-install-root=" + str(exe.parent / "vcpkg_installed")], timeout=1500)
        if r.returncode:
            sys.exit("vcpkg could not install SDL3")
    return root


def sound_blocks(gen, sources):
    """The translated 68000 blocks of a sound_cpu game among its sources: a note when there are none, a refusal of two."""
    config = gen / "sat_game.h"
    if not config.is_file() or not re.search(r"^#define SAT_SOUND_CPU\b", config.read_text(encoding="utf-8"), re.M):
        return None
    table = re.compile(r"^const M68kNative sat_m68k_native\b", re.M)
    found = [p for p in sources if table.search(pathlib.Path(p).read_text(encoding="utf-8", errors="replace"))]
    if len(found) > 1:
        sys.exit("sound_cpu: more than one file of translated 68000 blocks: " + ", ".join(found))
    if not found:
        print("build_saturn: sound_cpu without translated 68000 blocks, so the interpreter runs the sound driver. To add them, "
              "record a replay with DP_M68K_PCS=PREFIX, then: py -3.12 tools/m68k_translate.py --rec PREFIX "
              "--out GAME_SRC/<game>_m68k_native.c", flush=True)
    return found[0] if found else None


def guest_clang(want, cl_only):
    """(clang-cl.exe, the pinned 32-bit environment) for --guest-compiler want, or None: cl compiles the translations."""
    if want == "msvc" or (want == "auto" and cl_only):
        return None
    if cl_only:
        sys.exit("--guest-compiler clang-cl does not go with --asan, --o1, --check or --pgo")
    cfg = game_config.toolchain()
    from core import toolcfg  # noqa: E402  (on the path through toolchain)
    line = f'call "{game_config.vcvars32()}" {" ".join(toolcfg.vcvars_args(cfg))} >nul && set'
    out = subprocess.run(f'cmd /d /s /c "{line}"', capture_output=True, text=True, errors="replace", timeout=300).stdout
    env = {k.upper(): v for k, _, v in (row.partition("=") for row in out.splitlines()) if k and v}
    clang = toolcfg.guest_clang(env)
    if not clang and want == "clang-cl":
        sys.exit("--guest-compiler clang-cl: no clang-cl.exe on PATH or in Visual Studio (its component \"C++ Clang tools for Windows\")")
    print("build_saturn: the translations are compiled by " + (clang or "cl (auto: no clang-cl.exe)"), flush=True)
    return (clang, env) if clang else None


def guest_objects(tool, sources, inc, obj, jobs):
    """The translations' objects by clang-cl, jobs at a time; exits with the first errors."""
    clang, env = tool
    flags = [f if f != "/O1" else "/O2" for f in FLAGS] + GUEST_CLANG

    def one(source):
        out = obj / (pathlib.Path(source).stem + ".obj")
        out.unlink(missing_ok=True)
        try:
            r = subprocess.run([clang, "/c", *flags, *inc, f"/Fo{out}", str(source)], cwd=obj, env=env, capture_output=True, text=True,
                               errors="replace", timeout=1200)
        except subprocess.TimeoutExpired:
            return str(out), f"{source}: over 1200 s"
        return str(out), "" if r.returncode == 0 else f"{source}\n{(r.stdout + r.stderr)[:3000]}"

    with ThreadPoolExecutor(max(1, jobs)) as pool:
        done = list(pool.map(one, sources))
    bad = [log for _, log in done if log]
    if bad:
        sys.exit("clang-cl failed on " + "\n".join(bad[:5]))
    return [out for out, _ in done]


def run(gen, exe, check, jobs, asan=False, game_src=None, extra_src=(), o1=False, pgo=None,
        native_c=None, native_c_manifest=None, guest_compiler="auto"):
    gen = pathlib.Path(gen).resolve()
    exe = pathlib.Path(exe).resolve()
    gsrc = pathlib.Path(game_src).resolve() if game_src else None  # the game's own code in the kit (sat_hooks.h's table)
    hooks = sorted(str(p) for p in gsrc.glob("*.c")) if gsrc else [str(KIT / "none" / "sat_hooks_none.c")]
    hooks += [str(pathlib.Path(p).resolve()) for p in extra_src]  # a game's generated C (its 68000 driver's translated blocks)
    hooks = list({os.path.normcase(p): p for p in hooks}.values())  # a file in --game-src and named by --extra-src: once
    sound_blocks(gen, hooks)
    try:
        replacements, native_flags = sat_native_c.build_inputs(gen, native_c, native_c_manifest, hooks)
    except (OSError, ValueError, KeyError) as exc:
        sys.exit(f"native_c: {exc}")
    if replacements and (os.getenv("PORT_LUA_MAP") or (gsrc and (gsrc / "addons/lua_mods/design_map.json").is_file())):
        sys.exit("native_c: runtime Lua call hooks cannot be enabled in a zero-hook build")
    vc = game_config.vcvars32()
    if not vc:
        sys.exit("no 32-bit Visual Studio environment (set VCVARS32 or config.local.json vcvars)")
    exe.parent.mkdir(parents=True, exist_ok=True)
    sdl = sdl3(exe)
    # base/*.c only: the Core media library (base/media/) joins a kit that fills its PgMediaKit (the Dreamcast's
    # runtime/media_dc.c); this kit plays its FILM movies itself (sat_movie.c) and fills none yet.
    kit = hooks + sorted(str(p) for p in KIT.glob("*.c")) + sorted(str(p) for p in BASE.glob("*.c")) + [str(gen / "scene_map.c")]
    cxx = sorted(str(p) for p in BASE.glob("*.cpp")) + sorted(str(p) for p in BASE.glob("third_party/*.cpp"))  # imgui_build.cpp
    chunks = [] if check else [str(gen / n) for n in (gen / "sat_chunks.txt").read_text().split()] + [str(gen / "sat_table.c"), str(gen / "txextra.c")]
    inc = (["/I" + str(gsrc)] if gsrc else []) + ["/I" + str(KIT), "/I" + str(BASE), "/I" + str(TC_RT), "/I" + str(gen), "/I" + str(sdl / "include")]
    names = {pathlib.Path(p).stem.lower() for p in kit + cxx + chunks}
    for source in replacements:
        stem = pathlib.Path(source).stem.lower()
        if stem in names:
            sys.exit(f"native_c: duplicate object name {stem}.obj")
        names.add(stem)
    kit.extend(replacements)
    inc.extend(native_flags)
    obj = exe.parent / "obj"
    obj.mkdir(exist_ok=True)
    asan = asan or os.environ.get("DP_ASAN") == "1"
    # the DLL C runtime under ASan: the static one (/MT) needs LIBVCASAN.lib, which the x86 Build Tools on build box A lack
    flags = [f if f != "/MT" else "/MD" for f in FLAGS] + ["/fsanitize=address", "/Z7"] if asan else list(FLAGS)
    o1 = o1 or os.environ.get("DP_SAT_O1") == "1"
    guest = guest_clang(guest_compiler, bool(asan or o1 or pgo or check))
    whole = not (o1 or asan or check)  # whole-program optimisation (not with ASan)
    if not o1:
        flags = [f if f != "/O1" else "/O2" for f in flags] + (["/GL"] if whole else [])
    ltcg = ["/LTCG", "/CGTHREADS:8"] if whole else []
    pgd = str(exe.with_suffix(".pgd"))
    if pgo and whole:
        ltcg += ["/GENPROFILE:PGD=" + pgd] if pgo == "gen" else ["/USEPROFILE:PGD=" + pgd]
    if guest and chunks:
        chunks = guest_objects(guest, chunks, inc, obj, jobs)
    cl = ["cl"] + flags + [f"/MP{jobs}"] + inc + ["/Fo" + str(obj) + "\\"]
    rc, res = obj / "game_version.rc", obj / "game_version.res"  # the exe's name for Windows: the game's (exe_version.py)
    rc.write_text(exe_version.rc_text(exe_version.game_name(gen, "SAT_GAME_NAME") or "Saturn game", exe.name), encoding="utf-8")
    rcline = "" if check else subprocess.list2cmdline(["rc", "/nologo", "/fo", str(res), str(rc)]) + "\r\nif errorlevel 1 exit /b 1\r\n"
    import lua_kit
    mod_units = []
    lua_kit.configure("saturn_sh2", exe.parent, mod_units, cl, game=gsrc)
    kit.extend(map(str, mod_units))
    cl += CXX_FLAGS  # for the base's C++ files (the C files ignore them)
    if check:
        cl += ["/c"] + kit + cxx
    else:
        cl += kit + cxx + chunks + ["/Fe" + str(exe), "/link", "/MAP:" + str(exe.with_suffix(".map"))] + ltcg + ["/LIBPATH:" + str(sdl / "lib"), "SDL3.lib"] + KITLIBS + [str(res)] + (["/DEBUG", "/INCREMENTAL:NO"] if asan else [])
    if replacements:  # cmd.exe cannot hold a full kit and the added package in one line
        rsp = obj / "sat_native_c.rsp"
        rsp.write_text(subprocess.list2cmdline(cl[1:]), encoding="utf-16")
        cl = ["cl", "@" + str(rsp)]
    bat = exe.parent / "build_saturn.bat"
    cfg = game_config.toolchain()
    from core import toolcfg  # noqa: E402  (on the path through toolchain)
    pin = "".join(f" {a}" for a in toolcfg.vcvars_args(cfg))  # the judge's toolset: the default 14.38 miscompiles translated C
    bat.write_text(f'@echo off\r\ncall "{vc}"{pin}\r\nif errorlevel 1 exit /b 1\r\n' + rcline + subprocess.list2cmdline(cl) + "\r\n"
                   + ("if errorlevel 1 exit /b 1\r\nfor %%f in (clang_rt.asan_dynamic-i386.dll) do copy /y \"%%~$PATH:f\" "
                      f'"{exe.parent}" >nul\r\n' if asan and not check else "")
                   + ("if errorlevel 1 exit /b 1\r\nfor %%f in (pgort140.dll) do copy /y \"%%~$PATH:f\" "
                      f'"{exe.parent}" >nul\r\n' if pgo == "gen" and whole else ""), encoding="ascii")
    r = subprocess.run(["cmd", "/c", str(bat)], timeout=1500)
    if r.returncode == 0 and not check:
        shutil.copy2(sdl / "bin" / "SDL3.dll", exe.parent / "SDL3.dll")
    return r.returncode


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--gen", required=True)
    ap.add_argument("--exe", required=True)
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--extra-src", action="append", help="a generated .c file of the game's to compile with the kit (tools/m68k_translate.py's); repeatable")
    ap.add_argument("--game-src", help="a folder of the game's own .c files for the kit (its sat_game_table; none: the empty table)")
    ap.add_argument("--asan", action="store_true", help="AddressSanitizer (also DP_ASAN=1)")
    ap.add_argument("--o1", action="store_true", help="the judge's /O1 alone, no whole-program optimisation: the answer key (also DP_SAT_O1=1)")
    ap.add_argument("--pgo", choices=("gen", "use"), help="profile-guided optimisation: gen links an instrumented exe, use links with its game.pgd")
    ap.add_argument("--guest-compiler", choices=("auto", "msvc", "clang-cl"), default="auto", help="release guest compiler (auto prefers clang-cl)")
    sat_native_c.options(ap)
    a = ap.parse_args()
    sys.exit(run(a.gen, a.exe, a.check, a.jobs, a.asan, a.game_src, a.extra_src or (), a.o1, a.pgo, a.native_c, a.native_c_manifest, a.guest_compiler))
