"""Gate D. Lift synthetic VC-style call trees, compare composed leaves to
xbref and run generated shards through the real dispatcher and F6 memory."""
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess
import sys

from test_w32_port import HERE, Writer, build, compilers, image
from w32_discover import Workspace
from x86core import func

BASE = 0x101000


def call(at, dst):
    return b"\xe8" + struct.pack("<i", dst-at-5)


def programs():
    # ECX points to the object. Vtable slot zero switches between two getters.
    rows = {0x100: "8b4104 c3", 0x120: "8b4108 c3", 0x140: "8b442404 894104 c20400",
            0x160: "8b442408 894108 c20800", 0x180: "8b44240c 89410c c20c00",
            0x1a0: "8b0424 c3", 0x1c0: "8d442404 c3", 0x1e0: "89e0 c3",
            0x200: "8b01 ff10 c3", 0x220: "ffd0 c3", 0x240: "8b4104 8d0410 c3"}
    out = {at: bytes.fromhex(code) for at, code in rows.items()}
    for n, dst in enumerate((0x100, 0x140, 0x160, 0x180)):
        start = 0x280 + 0x20*n
        out[start] = b"\x52"*n + call(start+n, dst) + b"\xc3"
    # Direct chain, both register arguments and a virtual call in the hot loop.
    out[0x320] = call(0x320, 0x240) + b"\xc3"
    out[0x340] = call(0x340, 0x320) + b"\xc3"
    setup = bytes.fromhex("bb11000000 be22000000 bf33000000 bd44000000")
    out[0x360] = setup + call(0x374, 0x340) + bytes.fromhex("8d0418 8d0430 8d0438 8d0428 c3")
    out[0x390] = call(0x390, 0x200) + b"\xc3"
    out[0x3a0] = call(0x3a0, 0x3c0) + b"\xc3"
    out[0x3c0] = call(0x3c0, 0x3a0) + bytes.fromhex("8bc6 c3")
    out[0x400] = call(0x400, 0x420) + b"\xc3"
    out[0x420] = b"\x90"*305 + call(0x420+305, 0x340) + b"\x40"*405 + b"\xc3"
    out[0x800] = call(0x800, 0x340) + bytes.fromhex("8bd0 8b01 ff10 8d0410 c3")
    # Real stack arguments through ordinary direct ABI calls (above leaf limit).
    out[0x840] = b"\x90"*22 + bytes.fromhex("8b442404 c20400")
    out[0x860] = b"\x90"*22 + bytes.fromhex("8b442404 c3")
    out[0x880] = b"\x52"+call(0x881, 0x840)+b"\xc3"
    out[0x8a0] = b"\x52"+call(0x8a1, 0x860)+bytes.fromhex("83c404 c3")
    out[0x8c0] = call(0x8c0, 0x8e0)+b"\xc3"
    out[0x8e0] = b"\xc3"
    out[0x8f0] = b"\xc3"
    out[0x900] = bytes.fromhex("b82a000000 c3 c3")
    out[0x910] = bytes.fromhex("b82b000000 c20400")
    out[0x920] = bytes.fromhex("8bc1 c3")
    out[0x930] = call(0x930, 0x900) + b"\xc3"
    # Cross adapter and entry-table shard boundaries with precise fixtures.
    for a in range(0xa00, 0xac0):
        out[a] = b"\xc3"
    return {BASE+a: b for a, b in out.items()}


def oracle(module, results):
    sys.path.insert(0, str(HERE.parents[1]/"x86_core"))
    from xbref import machine as m, ops_int
    cpu = m.Machine(bytes(module.buf), module.base, bytes(m.SCR_SIZE+m.STK_SIZE))
    rows = []
    for n, target in enumerate((0x100, 0x140, 0x160, 0x180)):
        start = BASE+0x280+n*32
        insns = {**results[start].walk.insns, **results[BASE+target].walk.insns}
        for i in insns.values():
            if i.mn == "call":
                i.inline = True
        for arg in (0, 1, 0x80000000, 0xffffffff, 0x12345678):
            regs = [0x80, 0x102000, arg, 11, 22, 33, 44]
            cpu.run(m.Fn(start, insns, {}, {}), m.Vec(regs, m.STATUS, [0]*16, [0]*8))
            assert not cpu.calls and cpu.r[4] == m.ENTRY_ESP+4
            values = [start, arg, *cpu.r[:4], *cpu.r[5:], *(cpu.load(0x102004+j*4, 4) for j in range(3))]
            rows.append("    {"+",".join(f"0x{x:x}u" for x in values)+"},")
    return rows


def fixture(root, monkeypatch):
    module = image(root)
    data = module.buf
    struct.pack_into("<I", data, 376+8, 4096)
    struct.pack_into("<3I", data, 0x2004, 23, 37, 47)
    rows = programs()
    for addr, body in rows.items():
        off = addr-module.base
        data[off:off+len(body)] = body
    ws = Workspace.__new__(Workspace)
    ws.base, ws.buf, ws.imports = module.base, data, {}
    ws.sections = [dict(va=BASE, vsize=4096, rawsize=4096)]
    ws.starts, ws.functions = sorted(rows), {a: dict(addr=a) for a in rows}
    monkeypatch.setattr(func, "PORT", True)
    results = {a: func.translate(ws, a) for a in rows}
    for r in results.values():
        assert r.c, r.blockers
    writer = Writer(root/"src", {BASE+0x8e0: "msvc"})
    writer.analyse(results, data)
    p = writer.program
    assert [p.leaves[BASE+i][2] for i in (0x100, 0x140, 0x160, 0x180)] == [0, 4, 8, 12]
    assert not {BASE+i for i in (0x1a0, 0x1c0, 0x1e0, 0x320, 0x420, 0x840, 0x8e0)} & p.leaves.keys()
    for i in (0x200, 0x220, 0x390, 0x8c0, 0x8e0):
        assert p.gpr_in[BASE+i] == p.gpr_mod[BASE+i] == 255
    for i in (0x3a0, 0x3c0):
        assert p.gpr_in[BASE+i] & 64 and p.gpr_mod[BASE+i] == 17
    assert p.gpr_mod[BASE+0x340] == 17 and p.segments[BASE+0x340] == 8
    for a, r in results.items():
        writer.add(a, r.c, None if a >= BASE+0xa00 else {pc: data[pc-module.base:pc-module.base+i.size] for pc, i in r.walk.insns.items()})
    module.info["exe_sha256"] = hashlib.sha256(data).hexdigest()
    (root/"image.bin").write_bytes(data)
    (root/"media").mkdir()
    (root/"media/sample.exe").write_bytes(data)
    writer.tables(module, [BASE, *sorted(rows)], Path("sample.exe"))
    fast = sorted(writer.root.glob("fast_*.c"))
    text = "\n".join(f.read_text() for f in fast)
    assert "W_TAIL xb_fn_00101420_fast" in text and "static WFastIC" in text
    assert "w_call(c, xb_f_00101340" in text and text.count("W_VERIFY_CALL") >= 5
    site = next(s for s in text.splitlines() if "0x101379u, esp," in s)
    assert not re.search(r"c->(?:ebx|ebp|esi|edi)", site), site
    adapters = sorted(writer.root.glob("adapters_*.c"))
    assert len(adapters) == 4 and max(len(p.read_text().splitlines()) for p in adapters) <= 395
    assert not list(writer.root.glob("adapter_*.c"))
    assert len(list(writer.root.glob("entries_*.c"))) == 2
    slow = "\n".join(p.read_text() for p in writer.root.glob("slow_*.c"))
    for pc in ("00101900", "00101910", "00101920", "001018f0"):
        assert "void xb_fn_"+pc in text and "xb_slow_"+pc not in text+slow
    assert "xb_slow_001018e0" in slow  # opaque nonlocal save target
    assert "xb_slow_00101100" in slow and "xb_slow_00101220" in slow
    for f in fast:
        f.write_bytes(b"#define W32_VERIFY_LEAVES 1\n"+f.read_bytes())
    driver = writer.root/"driver.c"
    template = (HERE/"w32_wave_d.c").read_text()
    for header in ("w32_fixture.h", "w32_calls.h"):
        template = template.replace(f'"{header}"', '"'+(HERE/header).as_posix()+'"')
    driver.write_text(template.replace("/* VECTORS */", "\n".join(oracle(module, results))))
    return [writer.root/name for name in writer.hashes]+[driver]


def test_wave_d(tmp_path, monkeypatch, compilers):
    guest = fixture(tmp_path, monkeypatch)

    def run(out, binary):
        p = subprocess.run([binary, "--headless", "--addons", "off", "--image", tmp_path/"image.bin",
                            "--media", tmp_path/"media", "--save", out/"save"], cwd=tmp_path,
                           capture_output=True, text=True, timeout=35)
        assert p.returncode == 4 and "hook_count=0" in p.stderr and "Wave D parity" in p.stderr, p.stderr
        print(out.name, next(s for s in p.stderr.splitlines() if "Wave D parity" in s))

    for out, binary in compilers(tmp_path, [], build.runtime([])+guest, force_matrix=True):
        run(out, binary)
    env, sdl = build.environment("14.44"), build.sdk(tmp_path)
    llvm = Path(env["VCINSTALLDIR"])/"Tools/Llvm/x64/bin"
    if (llvm/"lld-link.exe").is_file():
        out = tmp_path/"thin"
        host = Path(os.environ.get("W32_TEST_HOST_CACHE", tmp_path.parent/"host"))
        objects = build.compile_units(host, build.host(), env, sdl)
        objects += build.compile_units(host/"runtime/14.44", build.runtime([]), env, sdl)
        bundles = build.compile_units(out, guest, env, sdl, thin_lto=True)
        assert sum("bundle" in p.name for p in bundles) >= 2
        assert all(p.read_bytes()[:4] == b"BC\xc0\xde" for p in bundles)
        run(out, build.link(out, objects+bundles, env, sdl, thin_lto=True))
