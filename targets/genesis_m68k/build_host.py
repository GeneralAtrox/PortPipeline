"""Build a shared-host Genesis play executable from a cartridge and its PC traces."""
import argparse
import json
import hashlib
import os
import runpy
from pathlib import Path
import shutil
import subprocess

from verify_installed import stamp, sha
from build import audio_objects, generate, lift, compile_shards
from gen_native_c import arguments, select

KIT = Path(__file__).resolve().parent
BASE = KIT.parents[1] / "port" / "base"
LIBS = "user32 gdi32 winmm kernel32 shell32 advapi32 ole32 d3d11 dxgi dxguid dbghelp comctl32 bcrypt"
KEYS = "Z=A,X=B,C=X,RETURN=START,KP_ENTER=START,UP=UP,DOWN=DOWN,LEFT=LEFT,RIGHT=RIGHT"


def bundle(data, addons=True):
    """One source of truth for the dispatch leaders and the runtime hook table."""
    sha256 = hashlib.sha256(data).hexdigest()
    names, leaders, sources = [], [], []
    for path in sorted(KIT.glob("addons/*/build.py")) if addons else ():
        spec = runpy.run_path(str(path))
        if sha256 not in spec["ROMS"]:
            continue
        name = path.parent.name
        pcs = spec["HOOK_PCS"]
        names.append(name)
        sources.append(path.with_name("addon.c"))
        leaders.extend(pcs)
        Path(name + ".inc").write_text(
            "static const u32 hook_pcs[] = {" + ", ".join(map(hex, pcs)) + "};\n"
            "static const u32 hashes[] = {" + ", ".join(map(hex, spec["ROMS"].values())) + "};\n")
    lines = [f"extern const PortAddon {name};" for name in names]
    if names:
        lines.append("static const PortAddon *const bundled[] = {" +
                     ", ".join("&" + name for name in names) + "};")
        lines.append(f"const PortAddons port_game_addons = {{bundled, {len(names)}}};")
    Path("gen_addons.inc").write_text("\n".join(lines) + "\n")
    return sources, leaders


def compile_host(sdl, optimization="/O1"):
    sources = sorted(BASE.glob("*.c")) + sorted(BASE.glob("*.cpp")) + sorted(BASE.glob("third_party/*.cpp"))
    obj = Path("obj_base").resolve()
    obj.mkdir(exist_ok=True)
    flags = ["/nologo", optimization, "/fp:strict", "/MT", "/GS-", "/D_CRT_SECURE_NO_WARNINGS",
             "/std:c++20", "/EHsc", "/permissive-", "/utf-8", "/DNOMINMAX", "/DWIN32_LEAN_AND_MEAN",
             "/W4", "/WX", "/MP16", "/I"+str(BASE), "/I"+str(sdl/"include"), "/c", "/Fo"+str(obj)+"/",
             '/DPORT_KEYS="' + KEYS + '"']
    rsp = Path("base.rsp")
    rsp.write_text("\n".join(subprocess.list2cmdline([str(a)]) for a in [*flags, *sources]))
    subprocess.run(["cl", "@base.rsp"], check=True)
    shutil.copy2(sdl/"bin"/"SDL3.dll", "SDL3.dll")
    return [obj/(p.stem+".obj") for p in sources]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdl", type=Path, required=True, help="x64-windows prefix with SDL3")
    parser.add_argument("--title", required=True)
    parser.add_argument("--roms", type=Path, required=True)
    parser.add_argument("regions", nargs="+", choices=["Europe", "USA", "Japan"])
    parser.add_argument("--nativise", default="on")
    parser.add_argument("--asan", action="store_true")
    parser.add_argument("--checked", action="store_true", help="enable runtime checks without optimization")
    parser.add_argument("--debug", action="store_true")
    parser.add_argument("--interpreter", action="store_true", help="no translated cartridge blocks")
    parser.add_argument("--addons", choices=["on", "off"], default="on",
                        help="off: link no add-on and compile the instruction hook test out")
    arguments(parser)
    args = parser.parse_args()
    if args.checked and args.asan:
        parser.error("MSVC runtime checks and AddressSanitizer require separate builds")
    flags = []
    opt = "/Od" if args.debug or args.checked else "/O1"
    fast = "/Od" if args.debug or args.checked else "/O2"
    if args.asan:
        flags.extend(["/fsanitize=address", "/Zi", "/FS"])
    if args.debug or args.checked:
        flags.extend(["/Zi", "/FS"])
    if args.checked:
        flags.append("/RTC1")
    if flags:
        os.environ["_CL_"] = " ".join(flags)
    build = stamp()
    defines = [f'/DPORT_BUILD_GIT="{build["git_commit"]}"',
               f'/DPORT_SOURCE_HASH="{build["source_hash"]}"',
               f'/DPORT_DIRTY="{str(build["dirty"]).lower()}"']
    audio = audio_objects(Path.cwd(), fast)
    if not audio:
        parser.error("Set CHIPS and YM to build the play runtime")
    objects = compile_host(args.sdl, opt)
    regions = {}
    for region in args.regions:
        code = {"Europe": 192, "USA": 128, "Japan": 0}[region]
        data = (args.roms/(region+".md")).read_bytes()
        traces = [Path(region+".pcs"), *sorted(Path.cwd().glob(region+"-*.pcs"))]
        native = select(args.native_c, args.native_c_manifest, data)
        sources, leaders = bundle(data, args.addons == "on")
        counts = native.flags()
        if not sources and (native.routines or args.addons == "off"):
            counts.append("/DGEN_NO_HOOKS")
        cases = [] if args.interpreter else lift(data, *traces)
        _, digest = generate(cases, data, args.nativise, leaders=leaders, native=native)
        shards = compile_shards(["/nologo", fast, "/MT", "/W4", "/WX", "/std:c11", "/DPLAY"])
        subprocess.run(["cl", "/nologo", opt, "/MT", "/W4", "/WX", "/std:c11", "/utf-8",
                        "/D_CRT_SECURE_NO_WARNINGS", "/I"+str(Path.cwd()), "/I"+str(KIT), "/I"+str(BASE),
                        "/I"+str(args.sdl/"include"), "/DPLAY", "/DGEN_HOST", f"/DREGION={code}",
                        f'/DGEN_GAME="{args.title}"', f"/DEXPECTED={digest}u", *defines, *counts, *audio,
                        KIT/"machine.c", KIT/"gen_host.c", KIT/"gen_hook.c", KIT/"gen_fcap.c", *sources, *shards, *objects, "/Fe:"+region+"play.exe",
                        "/link", "/WX", args.sdl/"lib"/"SDL3.lib", *(lib+".lib" for lib in LIBS.split())],
                       check=True)

        regions[region] = {"exe_sha256": sha(Path(region + "play.exe")),
                           "rom_sha256": sha(args.roms / (region + ".md")),
                           "nativise": "interpreter" if args.interpreter else args.nativise}
        if native.routines:
            regions[region]["native_c"] = native.record()
    if stamp() != build:
        raise RuntimeError("build inputs changed during compilation")
    manifest = {"build": build, "sdl_sha256": sha(Path("SDL3.dll")), "regions": regions}
    Path("manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
