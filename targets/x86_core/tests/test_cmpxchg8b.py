"""CMPXCHG8B alias, flag and write-cycle checks against xbref and native x86."""
import subprocess

import pytest

from test_atomic_rmw import compile_driver, instruction, func, m


@pytest.mark.parametrize("bad", ["0fc7c8", "f00fc7cb", "0fc700", "f00fc710", "f0f30fc708"])
def test_reject_non_memory_or_wrong_extension(bad):
    assert instruction(bad).mn is None


def forms():
    for lock in (False, True):
        for k, reg in enumerate(("eax", "ecx", "edx", "ebx")):
            i = instruction(("f0" if lock else "") + "0fc70%x" % (8+k))
            assert i.mn == "cmpxchg8b" and i.lock == lock and i.ops[0][5] == 64
            assert func.lift_one(i)[1] == (0, m.ZF, 0, 0)
            yield i, ("lock " if lock else "") + "cmpxchg8b qword ptr [" + reg + "]"


DRIVER = r"""
#include <stdio.h>
#include <stdlib.h>
#include "xb_rt.h"
static u8 ram[32];
static u32 addr;
static int writes;
u8 *w_ptr(u32 p, u32 n, int write) {
    if (p != addr || n != 8 || !write) abort();
    ++writes;
    return ram+1;
}
int main(void) {
    addr = (u32)(uintptr_t)(ram+1);
    printf("%u\n", addr);
    u32 j, flags, lo, hi;
    while (scanf_s("%u%u%u%u",&j,&flags,&lo,&hi)==4) {
        u32 r[4]={0x81234567,0x76543210,0xfedcba98,0x12345678};
        r[j%4]=addr;
        u32 eax=r[0], ecx=r[1], edx=r[2], ebx=r[3];
        u32 cf=flags&1, pf=flags>>2&1, af=flags>>4&1, zf=flags>>6&1, sf=flags>>7&1, of=flags>>11&1;
        lo ^= eax;
        hi ^= edx;
        memcpy(ram+1,&lo,4);
        memcpy(ram+5,&hi,4);
        writes=0;
        switch(j) {
        CASES
        default: return 1;
        }
        if (writes!=1) return 2;
        u32 status=cf|pf<<2|af<<4|zf<<6|sf<<7|of<<11;
        printf("%u %u %u %u %u ",eax,ecx,edx,ebx,status);
        u32 out[2];
        memcpy(out,ram+1,8);
        printf("%u %u\n",out[0],out[1]);
#ifdef _M_IX86
        memcpy(ram+1,&lo,4);
        memcpy(ram+5,&hi,4);
        u32 observed[4], bits;
        switch (j) {
        NATIVE
        default: return 3;
        }
        if (observed[0]!=eax || observed[1]!=ecx || observed[2]!=edx || observed[3]!=ebx ||
            (bits&0x8d5)!=status || memcmp(out,ram+1,8)) return 4;
#endif
    }
    return 0;
}
"""

NATIVE = """
case %d:
    __asm {
        mov eax, r[0]
        mov ecx, r[4]
        mov edx, r[8]
        mov ebx, r[12]
        push flags
        popfd
        %s
        pushfd
        pop bits
        mov observed[0], eax
        mov observed[4], ecx
        mov observed[8], edx
        mov observed[12], ebx
    }
    break;
"""


def test_cmpxchg8b(tmp_path):
    ops = list(forms())
    cases = "\n".join("case %d: %s break;" % (j, func.lift_one(i)[0]) for j, (i, _) in enumerate(ops))
    native = "".join(NATIVE % (j, asm) for j, (_, asm) in enumerate(ops))
    exe = compile_driver(tmp_path, DRIVER.replace("CASES", cases).replace("NATIVE", native))
    vectors = [(j, flags, lo, hi) for j in range(len(ops)) for flags in (0, m.STATUS, 0x81, 0x854)
               for lo, hi in ((0, 0), (1, 0), (0, 0x80000000), (0xffffffff, 3))]
    data = "".join("%d %d %d %d\n" % row for row in vectors)
    first, *lines = subprocess.check_output([exe], input=data, text=True).splitlines()
    addr = int(first)
    for line, (j, flags, lo, hi) in zip(lines, vectors, strict=True):
        r = [0x81234567, 0x76543210, 0xfedcba98, 0x12345678, 0, 0, 0]
        r[j % 4] = addr
        cpu = m.Machine(bytes(8), addr, bytes(m.SCR_SIZE + m.STK_SIZE))
        cpu.reset(m.Vec(r, flags, [0]*16, [0]*8))
        cpu.store(addr, 8, (r[0] ^ lo) | (r[2] ^ hi) << 32)
        cpu.wset.clear()
        cpu.undef = m.ZF
        cpu.ins = ops[j][0]
        m.OPS[cpu.ins.mn](cpu, cpu.ins)
        assert cpu.wset == set(range(addr, addr+8)) and not cpu.undef
        status = sum(bit * getattr(cpu, name) for bit, name in zip(
            (1, 4, 16, 64, 128, 2048), ("cf", "pf", "af", "zf", "sf", "of")))
        assert list(map(int, line.split())) == [*cpu.r[:4], status, cpu.load(addr, 4), cpu.load(addr+4, 4)]
