"""R5900 decoder. Common MIPS III encodings come from the N64 decoder; what the EE changes or adds is here."""
from targets.n64_mips.translator.mipstranslate.decode import GPR, Insn, decode as mips3


def table(text):
    return ["" if n == "-" else n for n in text.split()]


MMI = {0: "madd", 1: "maddu", 4: "plzcw", 16: "mfhi1", 17: "mthi1", 18: "mflo1", 19: "mtlo1", 24: "mult1", 25: "multu1",
       26: "div1", 27: "divu1", 32: "madd1", 33: "maddu1", 52: "psllh", 54: "psrlh", 55: "psrah", 60: "psllw",
       62: "psrlw", 63: "psraw"}
MMI_SUB = {
    8: table("paddw psubw pcgtw pmaxw paddh psubh pcgth pmaxh paddb psubb pcgtb - - - - - "
             "paddsw psubsw pextlw ppacw paddsh psubsh pextlh ppach paddsb psubsb pextlb ppacb - - pext5 ppac5"),
    40: table("- pabsw pceqw pminw padsbh pabsh pceqh pminh - - pceqb - - - - - "
              "padduw psubuw pextuw - padduh psubuh pextuh - paddub psubub pextub qfsrv - - - -"),
    9: table("pmaddw - psllvw psrlvw pmsubw - - - pmfhi pmflo pinth - pmultw pdivw pcpyld - "
             "pmaddh phmadh pand pxor pmsubh phmsbh - - - - pexeh prevh pmulth pdivbw pexew prot3w"),
    41: table("pmadduw - - psravw - - - - pmthi pmtlo pinteh - pmultuw pdivuw pcpyud - "
              "- - por pnor - - - - - - pexch pcpyh - - pexcw -"),
}
PMFHL = table("lw uw slw lh sh")
COP1S = {0: "add.s", 1: "sub.s", 2: "mul.s", 3: "div.s", 4: "sqrt.s", 5: "abs.s", 6: "mov.s", 7: "neg.s", 22: "rsqrt.s",
         24: "adda.s", 25: "suba.s", 26: "mula.s", 28: "madd.s", 29: "msub.s", 30: "madda.s", 31: "msuba.s",
         36: "cvt.w.s", 40: "max.s", 41: "min.s", 48: "c.f.s", 50: "c.eq.s", 52: "c.lt.s", 54: "c.le.s"}
VU1 = table("vaddx vaddy vaddz vaddw vsubx vsuby vsubz vsubw vmaddx vmaddy vmaddz vmaddw vmsubx vmsuby vmsubz vmsubw "
            "vmaxx vmaxy vmaxz vmaxw vminix vminiy vminiz vminiw vmulx vmuly vmulz vmulw vmulq vmaxi vmuli vminii "
            "vaddq vmaddq vaddi vmaddi vsubq vmsubq vsubi vmsubi vadd vmadd vmul vmax vsub vmsub vopmsub vmini "
            "viadd visub viaddi - viand vior - - vcallms vcallmsr - - - - - -")
VU2 = table("vaddax vadday vaddaz vaddaw vsubax vsubay vsubaz vsubaw vmaddax vmadday vmaddaz vmaddaw "
            "vmsubax vmsubay vmsubaz vmsubaw vitof0 vitof4 vitof12 vitof15 vftoi0 vftoi4 vftoi12 vftoi15 "
            "vmulax vmulay vmulaz vmulaw vmulaq vabs vmulai vclipw vaddaq vmaddaq vaddai vmaddai vsubaq vmsubaq "
            "vsubai vmsubai vadda vmadda vmula - vsuba vmsuba vopmula vnop vmove vmr32 - - vlqi vsqi vlqd vsqd "
            "vdiv vsqrt vrsqrt vwaitq vmtir vmfir vilwr viswr vrnext vrget vrinit vrxor")
C0 = {1: "tlbr", 2: "tlbwi", 6: "tlbwr", 8: "tlbp", 24: "eret", 56: "ei", 57: "di"}
ABSENT = {48, 50, 52, 56, 58, 60, 53, 61}  # ll, lwc2, lld, sc, swc2, scd, ldc1, sdc1: not on the R5900


def fields(w):
    return (w >> i & 31 for i in (21, 16, 11, 6))


def ee_name(w):
    """The name of an encoding the R5900 adds or changes; None: as MIPS III; "": reserved."""
    s, t, d, h = fields(w)
    op, fn = w >> 26, w & 63
    if op == 0:
        if fn in (10, 11):
            return ("movz", "movn")[fn-10]
        if fn in (40, 41):
            return ("mfsa", "mtsa")[fn-40]
        if 28 <= fn <= 31:
            return ""
        if fn == 15:
            return "sync.p" if h & 16 else "sync.l"
    elif op == 1 and t in (24, 25):
        return ("mtsab", "mtsah")[t-24]
    elif op == 28:
        if fn in MMI_SUB:
            return MMI_SUB[fn][h]
        if fn == 48:
            return "pmfhl." + PMFHL[h] if h < 5 else ""
        if fn == 49:
            return "pmthl.lw" if h == 0 else ""
        return MMI.get(fn, "")
    elif op in (30, 31, 51, 54, 62):
        return {30: "lq", 31: "sq", 51: "pref", 54: "lqc2", 62: "sqc2"}[op]
    elif op in ABSENT:
        return ""
    elif op == 16:
        if s == 8:
            return ("bc0f", "bc0t", "bc0fl", "bc0tl")[t] if t < 4 else ""
        if s in (0, 4):
            return ("mfc0", "mtc0")[s // 4]
        return C0.get(fn, "") if s == 16 else ""
    elif op == 17:
        if s in (0, 2, 4, 6):
            return ("mfc1", "cfc1", "mtc1", "ctc1")[s // 2]
        if s == 8:
            return None if t < 4 else ""
        return COP1S.get(fn, "") if s == 16 else "cvt.s.w" if s == 20 and fn == 32 else ""
    elif op == 18:
        return cop2_name(w, s, t, h, fn)
    return None


def cop2_name(w, s, t, h, fn):
    if s in (1, 2, 5, 6):
        return {1: "qmfc2", 2: "cfc2", 5: "qmtc2", 6: "ctc2"}[s]
    if s == 8:
        return ("bc2f", "bc2t", "bc2fl", "bc2tl")[t] if t < 4 else ""
    if s < 16:
        return ""
    if fn < 60:
        return VU1[fn]
    code = fn & 3 | h << 2
    return VU2[code] if code < len(VU2) else ""


def decode(w, pc=0):
    name = ee_name(w)
    if name is None:
        return mips3(w, pc)
    if not name:
        raise ValueError(f"reserved instruction {w:08x} at {pc:08x}")
    s, t, d, h = fields(w)
    imm = (w & 0x7fff) - (w & 0x8000)
    dest = (pc + 4 + imm*4) & 0xffffffff if name.startswith("bc") else None
    return Insn(pc, w, name, s, t, d, h, imm, operands(name, s, t, d, h, imm, dest, w), dest)


def operands(name, s, t, d, h, imm, dest, w):
    if dest is not None:
        return (dest,)
    op = w >> 26
    if op in (30, 31, 51, 54, 62):
        return (GPR[t] if op in (30, 31) else f"vf{t}" if op != 51 else t), imm, GPR[s]
    if op == 18 and s >= 16:
        return f"m{s & 15:x}", h, d, t
    if op in (16, 17, 18) and s < 16:
        return GPR[t], d
    if op == 17:
        return f"f{h}", f"f{d}", f"f{t}"
    return GPR[d], GPR[s], GPR[t], h
