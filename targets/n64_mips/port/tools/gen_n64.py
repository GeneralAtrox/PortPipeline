"""Build a cartridge-specific N64 port in the integration directory.
Nearest existing: translator/tools/compile_all.py - compiles judge harnesses only.
"""
import argparse
import hashlib
import json
import re
import shutil
import sys
from pathlib import Path

from build_host import base, build_host, compile_in, root, sdl
from static_blocks import generate, target

runtime = target / "port/runtime"
sys.path.insert(0, str(target / "tools"))
import n64rom


def copy_asan(out):
    name = "clang_rt.asan_dynamic-x86_64.dll"
    cfg = json.loads((root / "config.local.json").read_text())
    tools = Path(cfg["vcvars"]).parents[2] / "Tools/MSVC"
    version = re.search(r"-vcvars_ver=([\d.]+)", cfg.get("vcvars_args", ""))
    found = sorted(tools.glob(f"{version[1] if version else ''}*/bin/Hostx64/x64/{name}"))
    if not found:
        raise FileNotFoundError(f"{name} not under {tools}")
    shutil.copyfile(found[-1], out / name)


def build(args):
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    image, info = n64rom.load(args.cart)
    seeds = {6101: 0x3f, 6102: 0x3f, 6103: 0x78, 6105: 0x91}
    if info["cic"] not in seeds:
        raise ValueError("Unsupported CIC handoff")
    cart = info["id"][:3]
    gbi = {"NKT": 1, "NFX": 1, "NBK": 1, "NYW": 2, "NAL": 2,
           "CZL": 2, "NMQ": 2, "NPO": 2}.get(cart, 0)
    storage = {"SRAM32K": 32768, "FlashRAM128K": 131072}.get(info["save"], 0)
    eeprom = 0 if storage else (2048 if info["save"] == "EEPROM16K" else 512)
    if args.cart.resolve() != out / "cart.z64":
        (out / "cart.z64").write_bytes(image)
    name = image[32:52].decode("ascii", "replace").strip()
    sha = hashlib.sha256(image)
    digest = ",".join(map(str, sha.digest()))
    (out / "cart.h").write_text(f'#define CART_SHA256 {{{digest}}}\n'
                               f'#define CART_ID {json.dumps(info["id"])}\n'
                               f'#define CART_REV {image[63]}u\n'
                               f'#define CART_SHA256_HEX "{sha.hexdigest()}"\n'
                               f'#define CART_ENTRY 0x{info["entry"]:08x}u\n'
                               f'#define CART_SEED {seeds[info["cic"]]}u\n'
                               f'#define CART_MEMSIZE_OFFSET {0x3f0 if info["cic"] == 6105 else 0x318}u\n'
                               f'#define CART_STORAGE {storage}u\n'
                               f'#define CART_EEPROM {eeprom}u\n'
                               f'#define CART_F3DEX {gbi}\n'
                               f'#define CART_NEAD {dict(NKT=1, NFX=2, CZL=2, NYW=3, NAL=3, NBK=3, NPO=3, NMQ=3).get(cart, 0)}\n'
                               f'#define CART_MONITOR {int(info["id"][:3] == "NKT")}\n'
                               f'#define CART_RUMBLE {int(info["id"][:3] == "NFX")}u\n'
                               f'#define CART_PAK {int(cart != "NBK")}u\n'
                               f'#define CART_TITLE {json.dumps(name)}\n'
                               f'#define CART_CRC 0x{image[16:20].hex()}u\n')
    shader = (runtime / "n64_rdp_cc.hlsl").read_bytes()
    (out / "shader.h").write_text('static const char shader[]={' + ",".join(map(str,shader)) + ',0};')
    # QA builds add the boundary probe (and AddressSanitizer) to the host and the runtime, never to guest.lib.
    qa = ["/DDP_QA_BOUNDARY"] if args.qa or args.asan else []
    if args.asan:
        qa += ["/fsanitize=address", "/Zi"]
        copy_asan(out)
    host = out / "host/host.lib"
    guard = ("region_guard.c", "region_guard.h", "install.c", "host_main.cpp")
    guard = (*guard, "qa_trace.c", "qa_trace.h", "scene_dump.c", "session.c")
    if args.host or not host.exists() or any((base / f).stat().st_mtime > host.stat().st_mtime for f in guard):
        build_host(out, " ".join(qa))
    rt = target / "runtime"
    sources = sorted(p for p in runtime.glob("*.c") if p.name != "n64_gbi_interp.c") + [rt / f"tc_{name}.c" for name in ("mips", "tlb", "fp")]
    if args.profile:
        generate(args.profile, out)
    guest = out / "native/guest.lib"
    if args.discover or not guest.exists():
        (out / "discover.c").write_text('#include "n64.h"\nvoid install_blocks_cop1(void) {}\n')
        sources.append(out / "discover.c")
        guest = None
    flags = ["/nologo", "/std:c11", "/W4", "/WX", "/O2", "/fp:strict", "/MP4", "/utf-8",
             "/D_CRT_SECURE_NO_WARNINGS", f'/I"{rt}"', f'/I"{runtime}"', f'/I"{base}"',
             '/I.', "/Fen64_run.exe", *qa]
    libs = ['host/host.lib', f'"{sdl / "lib/SDL3.lib"}"', 'legacy_stdio_definitions.lib',
            'd3d11.lib dxgi.lib dxguid.lib windowscodecs.lib ole32.lib uuid.lib dbghelp.lib',
            'comctl32.lib bcrypt.lib user32.lib shell32.lib gdi32.lib advapi32.lib']
    sys.path.insert(0, str(root / "port/tools"))
    import lua_kit
    options = []
    lua_kit.configure("n64_rom", out, sources, options, out / "cart.z64", out)
    flags.extend(f'"{flag}"' for flag in options)
    if guest:
        libs.append("native/guest.lib")
    (out / "build.rsp").write_text("\n".join(flags + [f'"{s}"' for s in sources] + libs) + "\n")
    compile_in(out, ['cl @build.rsp'])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cart", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--profile", type=Path, action="append")
    parser.add_argument("--host", action="store_true", help="rebuild shared host")
    parser.add_argument("--discover", action="store_true", help="force interpreter for discovery")
    parser.add_argument("--qa", action="store_true", help="QA build: boundary probe and state hash (use with --host)")
    parser.add_argument("--asan", action="store_true", help="QA build under AddressSanitizer (use with --host)")
    build(parser.parse_args())
