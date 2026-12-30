"""Compare lifted stack rotation and counter branches with the slice oracle."""
from types import SimpleNamespace
import subprocess

from test_atomic_rmw import BASE, compile_driver, instruction, func, m
from x86core import lift
from xbref import fpu


def test_address_override_is_specific():
    assert instruction("67e3fc").ops == (("j", BASE - 1),)
    assert instruction("e300").mn == "jecxz"
    loop = instruction("67e200")
    assert loop.mn == "loop" and loop.addr16 and loop.ops == (("j", BASE+3),)
    for code in ("678b01", "6667e300", "f067e300", "f0d9f7"):
        assert instruction(code).mn is None


DRIVER = r"""
#include <stdio.h>
#include <string.h>
#include "xb_rt.h"
int main(void) {
    u32 top, flags, count, sw, tags;
    while (scanf_s("%u%u%u%u%u",&top,&flags,&count,&sw,&tags)==5) {
        XbCpu cpu={0}, *c=&cpu;
        c->ftop=top; c->fempty=tags; c->fsw=sw;
        for (u32 i=0;i<8;++i) {
            c->st[i].sig=0x8000000000000000ull+i;
            c->st[i].se=0x4000+i;
        }
        c->ecx=count;
        c->cf=flags&1; c->pf=flags>>2&1; c->af=flags>>4&1;
        c->zf=flags>>6&1; c->sf=flags>>7&1; c->of=flags>>11&1;
        XbCpu before=cpu;
        XB_ENTER(c);
        ROTATE
        u32 edge=TAKEN;
        XB_SAVE(c);
        flags=c->cf|c->pf<<2|c->af<<4|c->zf<<6|c->sf<<7|c->of<<11;
        if (memcmp(before.st,c->st,sizeof(c->st))) return 1;
        printf("%u %u %u %u %u %u\n",c->ftop,c->fsw,c->fempty,c->ecx,flags,edge);
    }
    return 0;
}
"""


def test_reference_all_tops_and_edges(tmp_path):
    rotate, branch = instruction("d9f7"), instruction("67e306")
    assert rotate.mn == "fincstp" and branch.mn == "jcxz"
    statement, effect = func.lift_one(rotate)
    cond, reads = lift.cond(branch.mn[1:])
    assert effect == lift.NONE and not reads
    exe = compile_driver(tmp_path, DRIVER.replace("ROTATE", statement).replace("TAKEN", cond))
    rows = [(top, flags, ecx, sw, tags) for top in range(8) for flags in (0, m.STATUS)
            for ecx in (0, 0x12340000, 1, 0xffffffff) for sw, tags in ((0, 255), (0x4721, 0x52))]
    data = "".join("%d %d %d %d %d\n" % row for row in rows)
    lines = subprocess.check_output([exe], input=data, text=True).splitlines()
    cpu = m.Machine(b"", BASE, bytes(m.SCR_SIZE + m.STK_SIZE))
    for line, (top, flags, ecx, sw, tags) in zip(lines, rows, strict=True):
        cpu.reset(m.Vec([0, ecx, 0, 0, 0, 0, 0], flags, [0]*16, [0]*8))
        cpu.fn = SimpleNamespace(insns={BASE+9})
        cpu.ftop, cpu.fsw, cpu.fempty, cpu.fundef = top, sw, tags, fpu.C1
        cpu.fst = [(0x4000+i, (1 << 63)+i) for i in range(8)]
        saved = cpu.fst.copy()
        m.OPS[rotate.mn](cpu, rotate)
        taken = m.OPS[branch.mn](cpu, branch) is not None
        assert cpu.fundef == fpu.C0 | fpu.C2 | fpu.C3 and cpu.fst == saved
        assert (cpu.ftop, cpu.fsw, cpu.fempty) == ((top+1) & 7, sw & ~fpu.C1, tags)
        assert taken == (ecx & 65535 == 0) and cpu.r[1] == ecx
        assert list(map(int, line.split())) == [cpu.ftop, cpu.fsw, cpu.fempty, ecx, flags, taken]
