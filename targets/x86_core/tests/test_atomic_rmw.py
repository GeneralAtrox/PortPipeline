"""Raw x86, xbref and compiled Win32 RMW helpers on the same operands."""
from pathlib import Path
import os
import shutil
import subprocess
import sys

import pytest

CORE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(CORE), str(CORE / "translator")]
from x86core import decode, decode_bits, func
from xbref import machine as m, ops_bits, ops_int

# Address in EBX, source in ECX. Include a high byte and an aliased address.
FORMS = ("f0fe03", "f0fe0b", "f00fc00b", "f00fb00b", "f0200b", "f0080b", "f0000b", "860b")
WIDE = ("f0ff03", "f0ff0b", "f00fc10b", "f00fb10b", "f0210b", "f0090b", "f0010b", "870b")
CODES = FORMS + WIDE + tuple("66" + op for op in WIDE) + (
    "f00fc11b", "f08623", "66f08303ff", "f0830b01", "f08323fe")
BASE, ADDR = 0x400000, m.SCR_BASE + 0xfff


def instruction(code):
    return decode.decode(bytes.fromhex(code), 0, BASE)


@pytest.mark.parametrize("code", ["f090", "f001c8", "f087c1", "f00303", "f08903", "f0f30103", "f0ff13"])
def test_invalid_lock(code):
    assert instruction(code).mn is None


def test_register_exchange():
    assert not decode_bits.atomic(instruction("87c1"))
    assert not decode_bits.atomic(instruction("91"))
    assert "xb_rmw" not in func.lift_one(instruction("87c1"))[0]
    with pytest.raises(decode.Undecodable):
        instruction("f0f00103")


def reference(i, eax, ecx, value, flags):
    cpu = m.Machine(b"", BASE, bytes(m.SCR_SIZE + m.STK_SIZE))
    cpu.reset(m.Vec([eax, ecx, 0, ADDR, 0, 0, 0], flags, [0]*16, [0]*8))
    cpu.ins = i
    cpu.store(ADDR, 4, value)
    m.OPS[i.mn](cpu, i)
    status = sum(bit * getattr(cpu, name) for bit, name in zip(
        (1, 4, 16, 64, 128, 2048), ("cf", "pf", "af", "zf", "sf", "of")))
    return (cpu.r[0], cpu.r[1], cpu.r[3], cpu.load(ADDR, 4), status), m.STATUS & ~cpu.undef


def raw(code, eax, ecx, value, flags):
    uc = pytest.importorskip("unicorn")
    from unicorn import x86_const as x
    u = uc.Uc(uc.UC_ARCH_X86, uc.UC_MODE_32)
    u.mem_map(BASE, 4096)
    u.mem_map(ADDR - 4095, 8192)
    u.mem_write(ADDR, value.to_bytes(4, "little"))
    u.mem_write(BASE, bytes.fromhex(code))
    regs = [x.UC_X86_REG_EAX, x.UC_X86_REG_ECX, x.UC_X86_REG_EBX]
    for reg, v in zip(regs + [x.UC_X86_REG_EFLAGS], (eax, ecx, ADDR, flags | 2)):
        u.reg_write(reg, v)
    u.emu_start(BASE, BASE + len(code)//2, count=1)
    return (*map(u.reg_read, regs), int.from_bytes(u.mem_read(ADDR, 4), "little"), u.reg_read(x.UC_X86_REG_EFLAGS))


def vectors():
    for j, code in enumerate(CODES):
        i = instruction(code)
        assert decode_bits.atomic(i)
        assert func.lift_one(i)[0].count("xb_rmw") == 1
        for v in (0, 1, 0x7fffffff, 0x80808080, 0x7f7f7f7f, 0xffffffff):
            for a in (v, v ^ 0xfaceffff):
                yield j, code, (a, 0x98760001, v, 1 if a == v else 0)


def test_raw_atomic():
    for _, code, args in vectors():
        expected, mask = reference(instruction(code), *args)
        actual = raw(code, *args)
        assert actual[:4] == expected[:4] and not (expected[4] ^ actual[4]) & mask, (code, args)


DRIVER = r"""
#include <windows.h>
#include <stdio.h>
#include "xb_rt.h"
static u8 ram[8192];
static u32 bound = 8192;
static jmp_buf fault;
u8 *w_ptr(u32 addr, u32 n, int write) {
    if (!write || addr > bound - n) longjmp(fault, 1);
    return ram + addr;
}
static DWORD WINAPI increment(void *arg) {
    (void)arg;
    for (int i = 0; i < 25000; i++) (void)xb_rmw32(8, XB_ADD, 1, 0);
    return 0;
}
int main(void) {
    HANDLE worker = CreateThread(NULL, 0, increment, NULL, 0, NULL);
    if (!worker) return 1;
    increment(NULL);
    WaitForSingleObject(worker, INFINITE);
    CloseHandle(worker);
    if (xb_rmw32(8, XB_SWAP, 0, 0) != 50000) return 2;
    bound = 4096;
    ram[4095] = 42;
    if (!setjmp(fault)) { (void)xb_rmw32(4095, XB_CAS, 1, 0); return 3; }
    if (ram[4095] != 42) return 4;
    bound = 8192;
    u32 j, eax, ecx, value, cf;
    while (scanf_s("%u%u%u%u%u", &j, &eax, &ecx, &value, &cf) == 5) {
        u32 ebx = GUEST, pf = 0, af = 0, zf = 0, sf = 0, of = 0;
        memcpy(ram + 4095, &value, 4);
        switch (j) {
        CASES
        default: return 5;
        }
        memcpy(&value, ram + 4095, 4);
        printf("%u %u %u %u %u\n", eax, ecx, ebx, value, cf|pf<<2|af<<4|zf<<6|sf<<7|of<<11);
    }
    return 0;
}
"""


def compile_driver(tmp_path, source):
    cc = os.environ.get("XB_TEST_CC", "cl")
    if not shutil.which(cc):
        pytest.skip("requires an x86 Visual Studio developer shell")
    (tmp_path / "driver.c").write_text(source)
    subprocess.run([cc, "/nologo", "/O2", "/W4", "/WX", "/fp:strict", "/DW32_PORT=1",
                    "/I" + str(CORE.parent / "win32_x86/runtime"), "driver.c"], cwd=tmp_path, check=True)
    return tmp_path / "driver.exe"


def test_compiled_atomic(tmp_path):
    cases = "\n".join("case %d: %s break;" % (j, func.lift_one(instruction(code))[0])
                      for j, code in enumerate(CODES))
    source = DRIVER.replace("CASES", cases).replace("GUEST", f"{ADDR}u")
    source = source.replace("if (!write", f"if (addr == {ADDR}u) addr = 4095;\n    if (!write")
    exe = compile_driver(tmp_path, source)
    data = "".join("%d %d %d %d %d\n" % (j, *args) for j, _, args in vectors())
    lines = subprocess.check_output([exe], input=data, text=True).splitlines()
    for line, (_, code, args) in zip(lines, vectors(), strict=True):
        expected, mask = reference(instruction(code), *args)
        actual = tuple(map(int, line.split()))
        assert actual[:4] == expected[:4] and not (expected[4] ^ actual[4]) & mask, (code, args)
