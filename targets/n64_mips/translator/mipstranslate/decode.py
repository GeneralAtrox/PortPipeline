"""Big-endian R4300 decoder. All control transfers have 32-bit guest destinations."""
from dataclasses import dataclass

GPR = "zero at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 s0 s1 s2 s3 s4 s5 s6 s7 t8 t9 k0 k1 gp sp s8 ra".split()
MAIN = """
- - j jal beq bne blez bgtz addi addiu slti sltiu andi ori xori lui
- - - - beql bnel blezl bgtzl daddi daddiu ldl ldr - - - -
lb lh lwl lw lbu lhu lwr lwu sb sh swl sw sdl sdr swr cache
ll lwc1 - - lld ldc1 - ld sc swc1 - - scd sdc1 - sd
""".split()
SPECIAL = """
sll - srl sra sllv - srlv srav jr jalr - - syscall break - sync
mfhi mthi mflo mtlo dsllv - dsrlv dsrav mult multu div divu dmult dmultu ddiv ddivu
add addu sub subu and or xor nor - - slt sltu dadd daddu dsub dsubu
tge tgeu tlt tltu teq - tne - dsll - dsrl dsra dsll32 - dsrl32 dsra32
""".split()
REGIMM = "bltz bgez bltzl bgezl - - - - tgei tgeiu tlti tltiu teqi - tnei - bltzal bgezal bltzall bgezall".split()
CP0 = {1:"tlbr", 2:"tlbwi", 6:"tlbwr", 8:"tlbp", 24:"eret"}
FP = "add sub mul div sqrt abs mov neg round.l trunc.l ceil.l floor.l round.w trunc.w ceil.w floor.w".split()
CMP = "f un eq ueq olt ult ole ule sf ngle seq ngl lt nge le ngt".split()


@dataclass(frozen=True)
class Insn:
    pc: int
    word: int
    name: str
    s: int
    t: int
    d: int
    h: int
    imm: int
    args: tuple
    dest: int | None = None

    @property
    def control(self):
        return self.dest is not None or self.name in ("jr", "jalr")

    @property
    def likely(self):
        return self.control and self.name.endswith("l") and self.name not in ("jal", "bltzal", "bgezal")

    def __str__(self):
        return self.name + (" " + ",".join(map(str, self.args)) if self.args else "")


def decode(w, pc=0):
    s, t, d, h = (w >> i & 31 for i in (21,16,11,6))
    a, b, c = GPR[s], GPR[t], GPR[d]
    op, fn, u = w >> 26, w & 63, w & 65535
    imm = u - 65536 if u & 32768 else u
    target = (pc + 4 + imm * 4) & 0xffffffff
    name, args, dest = MAIN[op], (), None
    if not w:
        name = "nop"
    elif op == 0:
        name = SPECIAL[fn]
        if fn in (0,2,3,56,58,59,60,62,63):
            args = c,b,h
        elif fn in (4,6,7,20,22,23):
            args = c,b,a
        elif fn in (8,17,19):
            args = (a,)
        elif fn == 9:
            args = c,a
        elif fn in (16,18):
            args = (c,)
        elif 24 <= fn <= 31 or 48 <= fn <= 54:
            args = a,b
        elif 32 <= fn <= 47:
            args = c,a,b
        elif fn in (12,13,15):
            args = (w >> 6 & 0xfffff,)
    elif op == 1:
        name = REGIMM[t] if t < len(REGIMM) else "-"
        if name.startswith("b"):
            args, dest = (a,target), target
        else:
            args = a,imm
    elif op in (2,3):
        dest = ((pc+4) & 0xf0000000) | ((w & 0x3ffffff) << 2)
        args = (dest,)
    elif op in (4,5,6,7,20,21,22,23):
        args, dest = ((a,b,target) if op & 2 == 0 else (a,target)), target
    elif op == 15:
        args = b,u
    elif 8 <= op <= 14 or op in (24,25):
        args = b,a,u if 12 <= op <= 14 else imm
    elif op in (16,17):
        if s in (0,1,4,5) or op == 17 and s in (2,6):
            name = ("mfc","dmfc","cfc","-","mtc","dmtc","ctc")[s] + str(op-16)
            args = b, (f"f{d}" if op == 17 and s not in (2,6) else d)
        elif op == 16 and s == 16:
            name = CP0.get(fn,"-")
        elif op == 17 and s == 8 and t < 4:
            name = ("bc1f","bc1t","bc1fl","bc1tl")[t]
            args, dest = (target,), target
        elif op == 17 and s in (16,17,20,21):
            fmt = {16:"s",17:"d",20:"w",21:"l"}[s]
            base = {32:"cvt.s",33:"cvt.d",36:"cvt.w",37:"cvt.l"}.get(fn)
            if fn < 16 and s < 20:
                base = FP[fn]
            elif fn >= 48 and s < 20:
                base = "c." + CMP[fn-48]
            if base and not base.endswith("." + fmt) and (s < 20 or fn in (32,33)):
                name = f"{base}.{fmt}"
                regs = f"f{h}",f"f{d}",f"f{t}"
                args = regs[1:] if fn >= 48 else regs if fn < 4 else regs[:2]
    elif op >= 26:
        args = (f"f{t}" if op in (49,53,57,61) else t if op == 47 else b),imm,a
    if name == "-":
        raise ValueError(f"reserved instruction {w:08x} at {pc:08x}")
    return Insn(pc,w,name,s,t,d,h,imm,args,dest)
