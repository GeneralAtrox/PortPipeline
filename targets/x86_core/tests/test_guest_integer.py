"""Integer and port forms against raw x86 and compiled guest services."""
from pathlib import Path
import struct
import subprocess
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_atomic_rmw import BASE, compile_driver, func, instruction, m, raw, reference
from x86core import decode_bits, lift


def port(monkeypatch, code):
    monkeypatch.setattr(decode_bits, "PORT", True)
    return instruction(code)


@pytest.mark.parametrize("code", ["cd29", "cd06", "cd80", "66cd29"])
def test_guest_trap(monkeypatch, code):
    i = port(monkeypatch, code)
    assert i.stop and i.mn == "int"
    text = func.lift_one(i)[0]
    assert "XB_SAVE(c)" in text and f"xb_trap(c, 0x400000u, {int(code[-2:], 16)}u); return;" in text
    uc = pytest.importorskip("unicorn")
    u = uc.Uc(uc.UC_ARCH_X86, uc.UC_MODE_32)
    u.mem_map(BASE, 4096)
    u.mem_write(BASE, bytes.fromhex(code))
    seen = []
    u.hook_add(uc.UC_HOOK_INTR, lambda u, vector, data: seen.append(vector))
    try:
        u.emu_start(BASE, BASE + i.size, count=1)
    except uc.UcError as exc:
        # Unicorn 2.1 reports software INT 6 as the invalid-opcode exception.
        assert code == "cd06" and exc.errno == uc.UC_ERR_INSN_INVALID
        assert i.ops[0][1] == 6
    else:
        assert seen == [i.ops[0][1]]


@pytest.mark.parametrize("code", ["66ed", "66ef", "66e542", "66e742"])
def test_word_io(monkeypatch, code):
    i = port(monkeypatch, code)
    text = func.lift_one(i)[0]
    assert "xb_port_" + i.mn in text and "16u" in text and i.ops[1] == 16
    uc = pytest.importorskip("unicorn")
    from unicorn import x86_const as x
    u = uc.Uc(uc.UC_ARCH_X86, uc.UC_MODE_32)
    u.mem_map(BASE, 4096)
    u.mem_write(BASE, bytes.fromhex(code))
    u.reg_write(x.UC_X86_REG_EDX, 0x10042)
    u.reg_write(x.UC_X86_REG_EAX, 0xabcd1234)
    seen = []
    u.hook_add(uc.UC_HOOK_INSN, lambda u, p, n, _: seen.append((p, n)) or 0xface, None, 1, 0, x.UC_X86_INS_IN)
    u.hook_add(uc.UC_HOOK_INSN, lambda u, p, n, v, _: seen.append((p, n, v)), None, 1, 0, x.UC_X86_INS_OUT)
    u.emu_start(BASE, BASE + i.size, count=1)
    assert seen == ([(66, 2)] if i.mn == "in" else [(66, 2, 0x1234)])
    assert u.reg_read(x.UC_X86_REG_EAX) == (0xabcdface if i.mn == "in" else 0xabcd1234)


@pytest.mark.parametrize("push,pop,seg", [("06", "07", 0), ("1e", "1f", 3), ("0fa0", "0fa1", 4), ("0fa8", "0fa9", 5)])
@pytest.mark.parametrize("prefix,width", [("", 32), ("66", 16)])
def test_selectors(monkeypatch, push, pop, seg, prefix, width):
    i = port(monkeypatch, prefix + push)
    j = port(monkeypatch, prefix + pop)
    assert i.ops == j.ops == (("seg", seg, width),)
    assert f"wr16(esp - {width // 8}u," in func.lift_one(i)[0]
    assert f"esp += {width // 8}u" in func.lift_one(j)[0]
    uc = pytest.importorskip("unicorn")
    from unicorn import x86_const as x
    u = uc.Uc(uc.UC_ARCH_X86, uc.UC_MODE_32)
    u.mem_map(BASE, 8192)
    u.mem_map(0x8000, 4096)
    u.reg_write(x.UC_X86_REG_GDTR, (0, BASE + 512, 255, 0))
    for k in (4, 7):
        u.mem_write(BASE + 512 + k*8, struct.pack("<Q", 0x00cff3000000ffff))
    value = [0x23, 0, 0, 0x23, 0x3b, 0][seg]
    reg = [x.UC_X86_REG_ES, 0, 0, x.UC_X86_REG_DS, x.UC_X86_REG_FS, x.UC_X86_REG_GS][seg]
    u.reg_write(reg, value)
    u.reg_write(x.UC_X86_REG_ESP, 0x9000)
    u.mem_write(BASE, bytes.fromhex(prefix + push + prefix + pop + "8c") + bytes([0xc0 | seg << 3]))
    u.emu_start(BASE, BASE + i.size, count=1)
    sp = 0x9000 - width // 8
    assert u.reg_read(x.UC_X86_REG_ESP) == sp
    assert int.from_bytes(u.mem_read(sp, width // 8), "little") == value
    u.emu_start(BASE + i.size, BASE + i.size + j.size + 2)
    assert u.reg_read(x.UC_X86_REG_EAX) == value
    assert u.reg_read(x.UC_X86_REG_ESP) == 0x9000


def test_segment_widths(monkeypatch):
    for reg in range(6):
        rm = "%02x" % (reg << 3)
        assert port(monkeypatch, "8c" + rm).ops[0][-1] == 16
        assert port(monkeypatch, "8c%02x" % (0xc0 | reg << 3)).ops[0][-1] == 32
        assert port(monkeypatch, "668c%02x" % (0xc0 | reg << 3)).ops[0][-1] == 16
        if reg != 1:
            assert port(monkeypatch, "8e" + rm).ops[1][-1] == 16
    for bad in ("8ec8", "8cf0", "8ef8", "f01e"):
        assert not port(monkeypatch, bad).mn


def test_double_shift16_raw():
    for n in (*range(33), 63, 255):
        for code in ("660fadc8", "660facc8%02x" % n, "660fa5c8", "660fa4c8%02x" % n):
            i = instruction(code)
            args = (0xdead9317, 0xab00 | n, 0, 0x8d5)
            expected, mask = reference(i, *args)
            actual = raw(code, *args)
            assert actual[:4] == expected[:4] and not (expected[4] ^ actual[4]) & mask
            if not n & 31:
                assert mask == lift.ALL
            if n & 31 > 16:
                assert not mask
                if i.ops[2][0] == "i":
                    assert func.lift_one(i)[1] == (0, 0, lift.ALL, 0)


def test_signed_word_bit_string():
    # A signed CX=-17 selects bit 15 of the word four bytes below EBX.
    base = m.SCR_BASE + 128
    for opcode, result in (("a3", 0x8123), ("ab", 0x8123), ("b3", 0x123), ("bb", 0x123)):
        cpu = m.Machine(b"", BASE, bytes(m.SCR_SIZE + m.STK_SIZE))
        cpu.reset(m.Vec([0, 0x1234ffef, 0, base, 0, 0, 0], 0, [0]*16, [0]*8))
        cpu.store(base-4, 4, 0xbeef8123)
        cpu.ins = instruction("660f"+opcode+"0b")
        m.OPS[cpu.ins.mn](cpu, cpu.ins)
        assert cpu.cf and cpu.load(base-4, 4) == 0xbeef0000 | result


def test_rotate_through_carry_full_turn():
    for code, count in (("d2d0", 9), ("d2d8", 18), ("66d3d0", 17), ("66d3d8", 17)):
        args = (0x12345678, count, 0, 0x8d5)
        values, mask = reference(instruction(code), *args)
        assert values[0] == args[0] and values[-1] == args[-1] and mask == lift.ALL


DRIVER = r"""
#include "xb_seg.c"
static jmp_buf fault;
void xb_x87_stop(XbCpu *c, const char *why) { (void)c; (void)why; longjmp(fault, 1); }
static u32 mem, trap, output;
void xb_trap(XbCpu *c, u32 pc, u32 kind) { (void)c; trap = pc == 0x400000 ? kind : 0; }
u32 rd16(u32 addr) { return addr == 12 ? mem & 65535u : 0; }
void wr16(u32 addr, u32 v) { if (addr == 12) mem = (mem & 0xffff0000u) | (u16)v; }
u32 xb_port_in(u32 p, u32 n) { return p == 66 && n == 16 ? 0xffffface : 0; }
void xb_port_out(u32 p, u32 n, u32 v) { if (p == 66 && n == 16) output = v; }
FUNCTIONS
int main(void) {
    static XbCpu cpu;
    mem = 0xbeef0000;
    cpu.esp = 16; cpu.edx = 66; cpu.eax = 0xabcd1234;
    out16(&cpu); in16(&cpu);
    if (cpu.eax != 0xabcdface || output != 0x1234) return 1;
    pushds(&cpu); popes(&cpu); reades(&cpu);
    if (cpu.eax != 0x23 || cpu.esp != 16 || mem != 0xbeef0023 || trap) return 2;
    cpu.eax = 0;
    if (!setjmp(fault)) { loadss(&cpu); return 3; }
    mem = 0; cpu.esp = 12; popes(&cpu);
    if (trap || cpu.esp != 16 || !(cpu.seg_null & 1)) return 4;
    mem = 0xffff; cpu.esp = 12;
    if (!setjmp(fault)) { popes(&cpu); return 9; }
    if (cpu.esp != 12) return 10;
    fastfail(&cpu);
    if (trap != 41) return 5;
    for (u32 n = 0; n < 64; n++) {
        cpu.eax = 0xdead9317; cpu.ecx = 0xab00 | n; cpu.cf = 1; cpu.of = 1;
        u32 v = (cpu.ecx << 16) | (cpu.eax & 65535), carry = 1;
        for (u32 k = 0; k < (n & 31); k++) { carry = v & 1; v = (v >> 1) | (carry << 31); }
        shift(&cpu);
        if (cpu.eax != (0xdead0000 | (v & 65535)) || cpu.cf != carry) return 6;
        if ((n & 31) == 1 && cpu.of != ((0x9317 ^ v) >> 15 & 1)) return 7;
        if ((n & 31) && (cpu.zf != (u32)!(v & 65535) || cpu.sf != (v >> 15 & 1) || cpu.pf != xb_par(v))) return 8;
    }
    return 0;
}
"""


def test_compiled_guest(monkeypatch, tmp_path):
    codes = dict(out16="66ef", in16="66ed", pushds="1e", popes="07", reades="8cc0", loadss="8ed0",
                 fastfail="cd29", shift="660fadc8", immediate="660facc811", memshift="660fad0b")
    def function(name, code):
        i = port(monkeypatch, code)
        tail = "" if i.stop else " XB_SAVE(c);"
        return "void %s(XbCpu *c) { XB_ENTER(c); %s%s }" % (name, func.lift_one(i)[0], tail)
    source = DRIVER.replace("FUNCTIONS", "\n".join(function(*row) for row in codes.items()))
    subprocess.run([compile_driver(tmp_path, source)], check=True)
