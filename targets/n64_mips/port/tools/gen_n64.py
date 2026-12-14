"""Build a cartridge-specific N64 port in the integration directory.
Nearest existing: translator/tools/compile_all.py - compiles judge harnesses only.
"""
import argparse
import hashlib
import json
import sys
from pathlib import Path

from build_host import base, build_host, compile_in, sdl
from static_blocks import generate, target

runtime = target / "port/runtime"
sys.path.insert(0, str(target / "tools"))
import n64rom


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
    digest = ",".join(map(str, hashlib.sha256(image).digest()))
    (out / "cart.h").write_text(f'#define CART_SHA256 {{{digest}}}\n'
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
    if not (out / "host/host.lib").exists() or args.host:
        build_host(out)
    rt = target / "runtime"
    sources = sorted(runtime.glob("*.c")) + [rt / f"tc_{name}.c" for name in ("mips", "tlb", "fp")]
    if args.profile:
        generate(args.profile, out)
    guest = out / "native/guest.lib"
    if args.discover or not guest.exists():
        (out / "discover.c").write_text('#include "n64.h"\nvoid install_blocks_cop1(void) {}\n')
        sources.append(out / "discover.c")
        guest = None
    flags = ["/nologo", "/std:c11", "/W4", "/WX", "/O2", "/fp:strict", "/MP4", "/utf-8",
             "/D_CRT_SECURE_NO_WARNINGS", f'/I"{rt}"', f'/I"{runtime}"', f'/I"{base}"',
             '/I.', "/Fen64_run.exe"]
    libs = ['host/host.lib', f'"{sdl / "lib/SDL3.lib"}"', 'legacy_stdio_definitions.lib',
            'd3d11.lib dxgi.lib dxguid.lib windowscodecs.lib ole32.lib uuid.lib dbghelp.lib',
            'comctl32.lib bcrypt.lib user32.lib shell32.lib gdi32.lib advapi32.lib']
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
    build(parser.parse_args())
