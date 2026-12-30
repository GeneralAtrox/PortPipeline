"""Win32 scalar instruction sequences, translated C and raw MSVC x86."""
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

CORE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(CORE), str(CORE / "translator")]
from xbref import machine as m, vectors  # registers the reference handlers
from x86core import decode, func
from x86core.workspace import Workspace

BASE = 0x401000
INPUTS = (0, 1, 2, 3, 8, 0x10000, 0x80000000, 0xffffffff)


def translate(code, addr=BASE):
    w = Workspace.__new__(Workspace)
    w.base, w.buf, w.wide = addr, code, True
    w.sections = [dict(va=addr, rawsize=len(code), vsize=len(code))]
    w.starts, w.functions = [addr], {addr: {}}
    result = func.translate(w, addr)
    assert result.c, result.blockers
    return result


def test_leave_implicit_frame_and_origin():
    cpu = m.Machine(b"", BASE, vectors.mem_image())
    cpu.reset(m.Vec([0]*7, m.STATUS, [0]*16, [0]*8))
    cpu.r[5] = m.ENTRY_ESP-32
    cpu.store(cpu.r[5], 4, 0x12345678)
    cpu.shadow[cpu.r[5]] = (("r", 4), 0)
    ins = decode.decode(b"\xc9", 0, BASE)
    assert ins.mn == "leave" and not ins.ops
    m.OPS[ins.mn](cpu, ins)
    assert cpu.r[4:6] == [m.ENTRY_ESP-28, 0x12345678]
    assert cpu.org[5] == (("r", 4), 0)
    assert cpu.flags_word() & m.STATUS == m.STATUS


@pytest.mark.parametrize("cc", range(16))
def test_bnd_near_condition(cc):
    raw = bytes([0xf2, 15, 128+cc])+bytes.fromhex("f9ffffff")
    i = decode.decode(raw, 0, BASE)
    assert i.size == 7 and i.ops == (("j", BASE),)
    assert i.mn == decode.decode(raw[1:], 0, BASE+1).mn
    short = decode.decode(bytes([0xf2, 112+cc, 253]), 0, BASE)
    assert short.size == 3 and short.mn == i.mn and short.ops == i.ops


def test_bnd_cookie_branch():
    w = translate(bytes.fromhex("f27502 f2c3 f2e900000000 c3")).walk
    assert [w.insns[BASE+i].mn for i in (0, 3, 5, 11)] == ["jne", "ret", "jmp", "ret"]


def test_aam_zero_is_terminal():
    result = translate(bytes.fromhex("d400 27"))
    assert list(result.walk.insns) == [BASE]
    assert "xb_divide_fault" in result.c and "xb_out:" not in result.c
    assert len(translate(bytes.fromhex("d40a c3")).walk.insns) == 2


def test_extended_fp_header():
    assert "xb_simd.h" in translate(bytes.fromhex("660f3a40c1ff c3")).c
    assert "xb_simd.h" not in translate(bytes.fromhex("f20f7cc1 c3")).c


def test_ud2_is_terminal():
    r = translate(bytes.fromhex("0f0b 40 c3"))
    assert list(r.walk.insns) == [BASE] and "xb_trap(c, 0x401000u, 6u)" in r.c
    with pytest.raises(m.Fault, match="invalid opcode"):
        m.OPS["ud2"](None, r.walk.insns[BASE])


@pytest.mark.parametrize("width", (16, 32))
@pytest.mark.skipif(not shutil.which("cl"), reason="requires MSVC")
def test_x86_frames_and_flags(width, tmp_path):
    # TEST /1 and BND JZ select the EDX marker. Record CF and ZF in CL and
    # CH immediately after TZCNT, before tearing down the local frame.
    code = bytes.fromhex("55 8bec 83ec10 f390 f6c901 f20f8405000000 ba01000000 " +
                         ("66 " if width == 16 else "") + "f30fbcc1 0f92c1 0f94c5 c9 c3")
    r = translate(code)
    cpu = m.Machine(code, BASE, vectors.mem_image())
    rows = []
    for v in INPUTS:
        vec = m.Vec([0xabcd0000, v, 0, 0, 0xf00d, 0, 0], 0, [0]*16, [0]*8)
        cpu.run(m.Fn(BASE, r.walk.insns, {}, {}), vec)
        assert cpu.r[4:6] == [m.ENTRY_ESP+4, 0xf00d]
        assert cpu.undef == m.STATUS & ~(m.CF | m.ZF)
        value = v & ((1 << width)-1)
        assert cpu.cf == (value == 0) and cpu.zf == (value & 1)
        rows.append("{%du,%du,%du,%du}" % (v, *cpu.r[:3]))
    emitted = "\n".join("__asm { _emit %d }" % b for b in code)
    source = r.c + translate(b"\x0f\x0b", BASE+256).c + HARNESS
    (tmp_path/"probe.c").write_text(source.replace("RAW_BYTES", emitted).replace("ROWS", ",".join(rows)))
    subprocess.run(["cl", "/nologo", "/W4", "/WX", "/O2", "/fp:strict", f"/I{CORE.parent/'win32_x86/runtime'}",
                    "probe.c", "/Feprobe.exe"], cwd=tmp_path, check=True)
    subprocess.run([tmp_path/"probe.exe"], cwd=tmp_path, check=True)


HARNESS = r"""
#include <assert.h>
static u32 word, trapped;
u32 rd32(u32 a) { assert(a == 0x3fcu); return word; }
void wr32(u32 a, u32 v) { assert(a == 0x3fcu); word = v; }
void xb_trap(XbCpu *c, u32 a, u32 kind) {
    assert(a == 0x401100u && c->esp == 0x404u); trapped = kind;
}
#ifdef _M_IX86
#include <windows.h>
static __declspec(naked) void original(void) {
RAW_BYTES
}
static void check_ud2(void) {
    __try {
        __asm { _emit 15 }
        __asm { _emit 11 }
        assert(0);
    } __except(GetExceptionCode() == EXCEPTION_ILLEGAL_INSTRUCTION ?
               EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {}
}
#endif
int main(void) {
    const u32 expected[][4] = {ROWS};
#ifdef _M_IX86
    check_ud2();
#endif
    for (u32 i = 0; i < sizeof expected/sizeof expected[0]; ++i) {
        XbCpu c = {0};
        u32 input = expected[i][0];
        c.eax = 0xabcd0000u; c.ecx = input; c.esp = 0x400; c.ebp = 0xf00d;
        xb_fn_00401000(&c);
        assert(c.eax == expected[i][1] && c.ecx == expected[i][2] && c.edx == expected[i][3]);
        assert(c.esp == 0x404 && c.ebp == 0xf00d);
        xb_fn_00401100(&c);
        assert(trapped == 6u);
#ifdef _M_IX86
        {
            u32 a, b, d;
            __asm {
                mov eax, 0xabcd0000
                mov ecx, input
                xor edx, edx
                call original
                mov a, eax
                mov b, ecx
                mov d, edx
            }
            assert(c.eax == a && c.ecx == b && c.edx == d);
        }
#endif
    }
    return 0;
}
"""
