"""Compare compiled register-only instructions against Unicorn's M68000."""
import ctypes as ct
import random
import json
from collections import Counter
import unicorn as uc
from unicorn import m68k_const as mc
from build import CartInsn, build


class State(ct.Structure):
    _fields_ = [("r", ct.c_uint32*16), ("pc", ct.c_uint32), ("sp", ct.c_uint32),
                ("cycles", ct.c_uint32), ("sr", ct.c_uint16), ("rest", ct.c_uint16)]


def compare():
    rng = random.Random(68000)
    engine = uc.Uc(uc.UC_ARCH_M68K, uc.UC_MODE_BIG_ENDIAN)
    engine.ctl_set_cpu_model(mc.UC_CPU_M68K_M68000)
    engine.mem_map(0, 65536)
    registers = [getattr(mc, "UC_M68K_REG_"+r+str(i)) for r in "DA" for i in range(8)]
    cases = []
    ops = {}
    for name, base in dict(moveq=0x7000, add=0xd080, sub=0x9080, cmp=0xb080,
                           and_l=0xc080, or_l=0x8080, eor=0xb180, move=0x2000,
                           swap=0x4840, neg=0x4480, not_l=0x4680, tst=0x4a80).items():
        for i in range(8):
            op = base | i
            if name == "moveq":
                op |= i << 9 | 0x80
            elif base >> 12 != 4:
                op |= (7-i) << 9
            pc = 0x1000 + len(ops)*8
            raw = op.to_bytes(2, "big")
            engine.mem_write(pc, raw + bytes.fromhex("40c7"))
            ops[pc] = name
            cases.append(CartInsn(bytes(pc)+raw, pc))
    build(cases, "oracle.dll", True)
    probe = ct.CDLL("./oracle.dll").probe
    counts = Counter()
    errors = Counter()
    for pc, name in ops.items():
        for i in range(32):
            s = State()
            s.pc = pc
            s.sr = 0x2000 | rng.randrange(32)
            engine.reg_write(mc.UC_M68K_REG_SR, s.sr)
            for j, r in enumerate(registers):
                s.r[j] = rng.getrandbits(32) if i else 0
                engine.reg_write(r, s.r[j])
            probe(ct.byref(s))
            engine.emu_start(pc, pc+2, count=1)
            regs = [engine.reg_read(r) for r in registers]
            npc = engine.reg_read(mc.UC_M68K_REG_PC)
            engine.emu_start(pc+2, pc+4, count=1)
            flags = engine.reg_read(mc.UC_M68K_REG_D7) & 31
            counts[name] += 1
            if regs != list(s.r) or npc != s.pc or flags != s.sr & 31:
                errors[name] += 1
    print(json.dumps(dict(cases=counts, mismatches=errors)))
    if errors:
        raise SystemExit(1)


if __name__ == "__main__":
    compare()
