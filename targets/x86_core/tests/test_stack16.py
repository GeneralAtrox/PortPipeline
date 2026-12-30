"""All PUSH/POP r16 forms against an independent x86-32 CPU and lifted C."""
import shutil
import subprocess
import sys
from pathlib import Path

import pytest

CORE = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(CORE), str(CORE / "translator")]
from xbref import machine, vectors  # noqa: F401 (register instruction handlers)
from x86core import decode, func


@pytest.mark.skipif(not shutil.which("cl"), reason="MSVC developer prompt required")
def test_word_stack(tmp_path):
    uc = pytest.importorskip("unicorn")
    from unicorn import x86_const as x
    regs = [getattr(x, "UC_X86_REG_" + r.upper()) for r in decode.REG32]
    pos = 0x1000
    lines = ['#include "xb_rt.h"', 'static u8 ram[8];',
             'u32 rd16(u32 a) { return ram[a & 7u] | ((u32)ram[(a+1u)&7u] << 8); }',
             'void wr16(u32 a, u32 v) { ram[a&7u] = (u8)v; ram[(a+1u)&7u] = (u8)(v>>8); }',
             'int main(void) {']
    # Cross the 64K boundary in both directions, including PUSH SP and
    # POP SP (the high half comes from the incremented ESP).
    for opcode in range(0x50, 0x60):
        buf = bytes((0x66, opcode))
        i = decode.decode(buf, 0, pos)
        assert i.size == 2 and i.ops == (("r", opcode & 7, 16),)
        m = machine.Machine(b"", pos, bytes(0x14000))
        m.reset(machine.Vec([0x76543210+k for k in range(7)], 0, [0]*16, [0]*8))
        sp = 0x30000 if opcode < 0x58 else 0x2fffe
        m.r[4] = sp
        cpu = uc.Uc(uc.UC_ARCH_X86, uc.UC_MODE_32)
        cpu.mem_map(pos, 4096)
        cpu.mem_write(pos, buf)
        cpu.mem_map(0x2f000, 8192)
        before = bytes.fromhex("1122334455667788")
        cpu.mem_write(0x2fffc, before)
        # Use memory callbacks at the same addresses in the reference.
        data = bytearray(before)
        m.load = lambda addr, n: int.from_bytes(data[addr-0x2fffc:addr+n-0x2fffc], "little")
        def store(addr, n, v):
            data[addr-0x2fffc:addr+n-0x2fffc] = v.to_bytes(n, "little")
        m.store = store
        lines.append("{")
        for r, name, v in zip(regs, decode.REG32, m.r):
            cpu.reg_write(r, v)
            lines.append(f"u32 {name} = {v}u;")
        lines.extend(f"ram[{(4+k)%8}] = {v};" for k, v in enumerate(before))
        cpu.emu_start(pos, pos+2)
        machine.OPS[i.mn](m, i)
        assert m.r == [cpu.reg_read(r) for r in regs]
        assert data == cpu.mem_read(0x2fffc, 8)
        lines.append(func.lift_one(i)[0])
        lines.extend(f"if ({reg} != {v}u) return {opcode};" for reg, v in zip(decode.REG32, m.r))
        lines.extend(f"if (ram[{(4+k)%8}] != {v}) return {opcode};" for k, v in enumerate(data))
        lines.append("}")
    lines.append("return 0; }")
    (tmp_path/"words.c").write_text("\n".join(lines))
    subprocess.run(["cl", "/nologo", "/W4", "/WX", "/O2", "/fp:strict", f"/I{CORE/'runtime'}",
                    f"/I{CORE.parent/'win32_x86/runtime'}", "words.c"], cwd=tmp_path, check=True)
    subprocess.run([tmp_path/"words.exe"], cwd=tmp_path, check=True)
