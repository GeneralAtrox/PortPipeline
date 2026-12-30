"""Build the x64 Win32 port in a private output tree with strict FP.

For gen_win32_x86.py --pc-profile output, ship only port.exe and SDL3.dll.
The same binary accepts --setup (or --setup-only), --verify-assets and
--assets for play. The workspace, compiler outputs and map stay private.
Nearest existing: xbp_compile.py - batches Xbox variants with XDK bindings.
"""
import argparse
from w32_compile import compile_all
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

PORT = Path(__file__).resolve().parents[1]
SHARED = PORT.parent / "runtime"
RUNTIME = PORT / "runtime"
BASE = PORT.parents[2] / "port/base"
LIBS = "user32 gdi32 winmm kernel32 shell32 advapi32 ole32 d3d11 dxgi dxguid comctl32 bcrypt dbghelp ws2_32 d3dcompiler"


def environment(version=""):
    if not version and os.getenv("VSCMD_ARG_TGT_ARCH") == "x64":
        return os.environ.copy()
    vswhere = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
    root = subprocess.check_output([vswhere, "-latest", "-products", "*", "-requires",
                                    "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                                    "-property", "installationPath"], text=True).strip()
    vc = Path(root) / "VC/Auxiliary/Build/vcvars64.bat"
    arg = " -vcvars_ver=" + version if version else ""
    source = os.environ.copy()
    source["PATH"] = str(vswhere.parent) + os.pathsep + source["PATH"]
    lines = subprocess.check_output(f'call "{vc}"{arg} >nul && set', env=source, shell=True,
                                    text=True, errors="replace")
    env = {k.upper(): v for k, _, v in (s.partition("=") for s in lines.splitlines()) if k}
    if env["VSCMD_ARG_TGT_ARCH"] != "x64" or not env["VCTOOLSVERSION"].startswith(version):
        raise RuntimeError("wrong MSVC target or version")
    return env


def sdk(out):
    if os.getenv("W32_SDL"):
        return Path(os.environ["W32_SDL"]).resolve()
    sys.path.insert(0, str(BASE.parent / "tools"))
    import build_saturn
    return build_saturn.sdl3(out / "w32_run.exe", "x64-windows")


# Manifest order is independent of PE import order and repeated declarations.
PACK_DLLS = {
    "ddraw": ("ddraw", "dsetup"),
    "audio": ("dsound", "cdaud", "msacm32"),
    "input": ("dinput", "dinput8"),
    "gdi": ("gdi32", "winspool.drv", "wr3fix"),
    "net": ("netapi32", "wsock32", "ws2_32", "wininet", "winhttp", "dplayx"),
    "avi": ("avifil32", "msvfw32"),
    "d3d_common": (),
    "d3d7": (),
    "d3d9": ("d3d9",),
    "d3dx9": ("d3dx9_25",),
    "gl": ("opengl32",),
    "d3d": ("d3d8", "d3d10", "d3d11", "d3d12"),
}
DLL_PACK = {dll: name for name, dlls in PACK_DLLS.items() for dll in dlls}


def select_packs(imports, declared=()):
    """Dynamic declarations are additive. Never remove a static dependency."""
    selected = set()
    # An explicit D3D7 declaration still wins for mixed-renderer games.
    imports = list(imports)
    dx9 = any(r["dll"].lower().removesuffix(".dll") == "d3d9" for r in imports)
    for row in imports:
        dll = row["dll"].lower().removesuffix(".dll")
        name = row.get("name") or ""
        if dll == "ddraw" and name in ("DirectDrawCreateEx", "DirectDrawEnumerateExA"):
            selected.add("ddraw" if dx9 else "d3d7")
        elif dll == "winmm" and name.lower().startswith(("waveout", "wavein", "mixer", "mci", "mmio", "aux")):
            selected.add("audio")
        elif dll == "gdi32" and name == "GetStockObject":
            continue  # USER32 class registration already supplies this in core.
        elif dll in DLL_PACK:
            selected.add(DLL_PACK[dll])
    if isinstance(declared, str):
        declared = [declared]
    for group in declared:
        for token in group.split(","):
            key = token.strip().lower().removesuffix(".dll")
            pack = "audio" if key in ("waveout", "winmm.waveout") else DLL_PACK.get(key, key)
            if pack not in PACK_DLLS:
                raise ValueError(f"unknown Win32 pack {token!r}")
            selected.add(pack)
    if "d3dx9" in selected:
        selected.add("d3d9")
    if "d3d9" in selected:
        selected.add("d3d_common")
    if "d3d7" in selected:
        selected.update(("ddraw", "d3d_common"))
    return [name for name in PACK_DLLS if name in selected]


def pack_dirs(packs):
    yield RUNTIME / "core"
    for name in select_packs([], packs):
        folder = RUNTIME / name
        if not (folder / "api.inc").is_file():
            raise ValueError(f"Win32 pack {name!r} is required but not implemented")
        yield folder


def registration(packs):
    # This X-macro list supplies API entries, descriptor names and pack types.
    # Preserve original DX3 export token order when all three are present.
    names = [p.name for p in pack_dirs(packs)][1:]
    api_order = [n for n in ("ddraw", "input", "audio") if n in names]
    api_order.extend(n for n in names if n not in api_order)
    lines = ["#ifdef API", *(f'#include "{n}/api.inc"' for n in api_order),
             "#elif defined(W32_PACK)", *(f"W32_PACK({n})" for n in names),
             "#else", *(f'#include "{n}/w32_{n}.h"' for n in names), "#endif"]
    return "\n".join(lines) + "\n"


def runtime(packs):
    return [src for folder in pack_dirs(packs) for src in sorted(folder.glob("*.c"))] + [SHARED / name for name in
        ("w32_imports.c", "xb_seg.c", "xb_x87_num.c", "xb_x87_conv.c", "xb_x87_trans.c")] + [
            SHARED.parents[1] / "x86_core/runtime/xb_x87_chop.c"]


def host():
    return sorted([*BASE.glob("*.c"), *BASE.glob("*.cpp"), *BASE.glob("third_party/*.cpp")])


def clang_cl(env):
    """W32_CLANG names a clang-cl.exe on hosts without the Visual Studio component."""
    return Path(os.environ.get("W32_CLANG") or Path(env["VCINSTALLDIR"]) / "Tools/Llvm/x64/bin/clang-cl.exe")


def compile_units(out, paths, env, sdl, clang=False, *, packs=None, thin_lto=False, pc=False, fixture=False):
    clang |= thin_lto
    sources = list(paths)
    if packs is None:
        packs = {p.parent.name for p in sources if p.parent.parent == RUNTIME and p.parent.name != "core"}
    obj = out / "obj"
    obj.mkdir(parents=True, exist_ok=True)
    cc = clang_cl(env) if clang else Path(env["VCTOOLSINSTALLDIR"]) / "bin/Hostx64/x64/cl.exe"
    config = out / "config"
    config.mkdir(exist_ok=True)
    selected = select_packs([], packs)
    if RUNTIME/"core/w32_packs.c" in sources:
        (config/"w32_active.inc").write_text(registration(selected), encoding="ascii")
        unit = config/"w32_pack_reg.c"
        definitions = [f"#define W32_HAS_{name.upper()} 1" for name in selected]
        enabled = [f"const int w_has_{name}={int(name in selected)};" for name in PACK_DLLS]
        limit = 8192 if {"d3d7", "d3d9"}.intersection(selected) else 256
        unit.write_text("\n".join([*definitions, '#include "w32_pack_reg.inc"', *enabled,
                                   f"const u32 w_object_limit={limit};", ""]), encoding="ascii")
        sources.append(unit)
    if "d3d_common" in select_packs([], packs):
        shader = (RUNTIME / "d3d_common/ffp.hlsl").read_text()
        (config / "w32_ffp.inc").write_text("\n".join(map(json.dumps, shader.splitlines(True))), encoding="ascii")
    # The GPU checkpoint serializer needs the pack's private Target type.
    # Compile it in that translation unit so layout changes are type checked
    # and the compiler tracks both inputs for incremental rebuilds.
    target = RUNTIME / "d3d9/dx9_target.c"
    if target in sources:
        unit = config / target.name
        unit.write_text('#include "d3d9/dx9_target.c"\n#include "w32_dx9_history.h"\n', encoding="ascii")
        sources[sources.index(target)] = unit
    inc = [config, RUNTIME / "core", RUNTIME, SHARED, BASE, sdl / "include"]
    flags = ["/nologo", "/c", "/utf-8", "/DW32_PORT=1", "/DNOMINMAX", "/DWIN32_LEAN_AND_MEAN",
             "/W4", "/WX", "/fp:strict", "/O2", *(f"/I{i}" for i in inc)]
    if pc:
        # Release assertions and WinRT source locations otherwise carry full
        # include paths in the executable even without a debug directory.
        flags.extend(["/DW32_PC_PROFILE", "/DPORT_SETUP_OWNS_WORK", "/DNDEBUG",
                      "/DWINRT_NO_SOURCE_LOCATION", "/DIMGUI_DISABLE_DEMO_WINDOWS"])
        if clang:
            for root in (PORT.parents[2], out, sdl):
                flags.append(f"/clang:-ffile-prefix-map={root}=.")
    if not clang and os.environ.get("W32_LTCG") == "1":
        flags.append("/GL")
    if os.environ.get("W32_ARCH"):  # AVX2 targets only
        flags.append("/arch:" + os.environ["W32_ARCH"])
    # Synthetic fixtures select assertions independently of the runtime.
    if fixture:
        flags.extend("/DW32_TEST_" + name.upper() for name in selected)
    if clang:
        flags.extend(["-Xclang", "-ffp-contract=off", "/clang:-mno-fma"])
    return compile_all(sources, obj, cc, env, flags, clang, thin_lto=thin_lto)


def link(out, objects, env, sdl, *, thin_lto=False, pc=False):
    binary = out / ("port.exe" if pc else "w32_run.exe")
    args = ["/nologo", "/machine:x64", "/stack:33554432", "/subsystem:console", f"/out:{binary}",
            f"/map:{out / 'port.map'}",
            *objects, *(s + ".lib" for s in LIBS.split()), sdl / "lib/SDL3.lib"]
    if pc:
        args += ["/Brepro", "/incremental:no", "/pdbaltpath:%_PDB%"]
    if thin_lto:
        jobs = max(1, int(os.getenv("W32_JOBS", "2")))
        args += [f"/opt:lldltojobs={jobs}", f"/threads:{jobs}"]
    elif os.environ.get("W32_LTCG") == "1":
        args.append("/LTCG")
    rsp = out / "link.rsp"
    rsp.write_text("\n".join(f'"{arg}"' for arg in args), encoding="utf-16")
    linker = Path(env["VCTOOLSINSTALLDIR"]) / "bin/Hostx64/x64/link.exe"
    if thin_lto:
        linker = clang_cl(env).with_name("lld-link.exe")
        if not linker.is_file():
            raise FileNotFoundError(f"--thin-lto needs {linker}")
    subprocess.run([linker, f"@{rsp}"], env=env, cwd=out, check=True)
    shutil.copy2(sdl / "bin/SDL3.dll", out)
    return binary


def build_inputs(out, extra=()):
    manifest = json.loads((out / "port.json").read_text(encoding="utf-8"))
    if manifest.get("hook_count", 0):
        raise ValueError("Win32 port requires zero hooks")
    if "modules" in manifest:
        data = (out/"workspace/image.bin").read_bytes()
        end = int.from_bytes(data[12:16], "little")
        metadata = json.dumps(dict(modules=manifest["modules"], imports=manifest["imports"]),
                              sort_keys=True).encode()
        if (not data[:end].rstrip(b"\0").endswith(metadata) or
                hashlib.sha256(data).hexdigest() != manifest["image_sha256"] or
                hashlib.sha256(data[:end]).hexdigest() != manifest["directory_sha256"]):
            raise ValueError("stale image bundle")
    generated = []
    if "pc_profile" in manifest:
        import w32_profile
        w32_profile.check(manifest)
        if "pc_profile.c" not in manifest["sources"]:
            raise ValueError("missing PC profile")
        profile = (out/"src/pc_profile.c").read_text(encoding="ascii")
        chunks = re.findall(r'^#include "(pc_files_[0-9]+\.inc)"$', profile, re.MULTILINE)
        if not chunks or set(chunks) != manifest["pc_profile"].keys():
            raise ValueError("incomplete PC inventory")
        for name, digest in manifest["pc_profile"].items():
            if hashlib.sha256((out/"src"/name).read_bytes()).hexdigest() != digest:
                raise ValueError("stale PC inventory")
        generated.extend(sorted((RUNTIME/"core/setup").glob("*.c")))
    elif "pc_profile.c" in manifest["sources"]:
        raise ValueError("missing PC inventory")
    for name, digest in manifest["sources"].items():
        path = out / "src" / name
        if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            raise ValueError(f"stale source {path}")
        generated.append(path)
    packs = select_packs(manifest["imports"], manifest.get("packs", []))
    packs = select_packs([], [*packs, *extra])
    return packs, runtime(packs) + generated


def release_env(env):
    # A developer shell can inject /Zi, /DEBUG or a machine-specific PDB.
    return {k: v for k, v in env.items() if k not in ("CL", "_CL_", "LINK", "_LINK_")}


def check_runner(binary, roots):
    data = binary.read_bytes().lower()
    for root in roots:
        for name in (str(root), root.as_posix()):
            if any(name.lower().encode(enc) in data for enc in ("utf-8", "utf-16-le")):
                raise ValueError(f"local build path in {binary.name}: {root}")


def build(out, extra=(), guest_compiler="msvc", *, thin_lto=False, msvc_version="14.44", cache=None):
    if thin_lto and os.getenv("W32_LTCG") == "1":
        raise ValueError("--thin-lto is incompatible with MSVC W32_LTCG")
    packs, sources = build_inputs(out, extra)
    env, sdl = environment("14.44"), sdk(out)
    guest = [p for p in sources if p.parent == out/"src"]
    pc = any(p.name == "pc_profile.c" for p in guest)
    common = [p for p in sources if p.parent != out/"src"]
    compiler = env if msvc_version == "14.44" else environment(msvc_version)
    clang = guest_compiler == "clang-cl"
    if pc:
        env, compiler = release_env(env), release_env(compiler)
    # The shared C++ host and linker use 14.44. Runtime C follows the
    # selected profile compiler. Only translated units use ThinLTO.
    cache = cache or out
    objects = compile_units(cache, host(), env, sdl, packs=[], pc=pc)
    objects += compile_units(out, common, compiler, sdl, pc and clang, packs=packs, pc=pc)
    objects += compile_units(out, guest, compiler, sdl, clang, packs=packs, thin_lto=thin_lto, pc=pc)
    binary = link(out, objects, env, sdl, thin_lto=thin_lto, pc=pc)
    if pc:
        roots = {PORT.parents[2], out, cache, sdl}
        roots.update(Path(env[k]) for k in ("USERPROFILE", "VCINSTALLDIR", "WINDOWSSDKDIR") if env.get(k))
        check_runner(binary, roots)
    return binary


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    parser.add_argument("--packs", action="extend", nargs="+", default=[])
    parser.add_argument("--guest-compiler", choices=("msvc", "clang-cl"), default="msvc")
    parser.add_argument("--msvc-version", choices=("14.38", "14.44"), default="14.44")
    parser.add_argument("--thin-lto", action="store_true", help="use clang-cl ThinLTO for guest units and lld-link")
    args = parser.parse_args()
    build(args.out.resolve(), args.packs, args.guest_compiler, thin_lto=args.thin_lto,
          msvc_version=args.msvc_version)
