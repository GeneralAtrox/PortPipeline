"""SSE1 and the Win32 wide extensions. Keep ordinary MMX and mandatory prefixes separate."""
from .decode_bits import PORT
from .decode_mmx import BINARY, SHIFT_IMM

ARITH = {0x51: "sqrt", 0x58: "add", 0x59: "mul", 0x5C: "sub", 0x5D: "min", 0x5E: "div", 0x5F: "max"}
LOGIC = {0x54: "andps", 0x55: "andnps", 0x56: "orps", 0x57: "xorps"}
PACKED = {**BINARY, 0x6c: "punpcklqdq", 0x6d: "punpckhqdq", 0xd4: "paddq", 0xf4: "pmuludq", 0xfb: "psubq"}
SHIFTS = {**SHIFT_IMM, (0x73, 3): "psrldq", (0x73, 7): "pslldq"}
EXTRA = {0x3800: "pshufb", 0x3801: "phaddw", 0x3817: "ptest",
         0x381e: "pabsd", 0x383d: "pmaxsd", 0x3840: "pmulld", 0x3a0f: "palignr", 0x3a63: "pcmpistri"}
WIDEN = {0x3820 + 16*z + i: "pmov" + ("zx" if z else "sx") + pair
         for z in range(2) for i, pair in enumerate(("bw", "bd", "bq", "wd", "wq", "dq"))}
EXTRA.update({0x3804: "pmaddubsw", 0x3810: "pblendvb", 0x3814: "blendvps", 0x3815: "blendvpd",
              0x3828: "pmuldq", 0x3829: "pcmpeqq", 0x382b: "packusdw", 0x3837: "pcmpgtq",
              0x3838: "pminsb", 0x3839: "pminsd", 0x383a: "pminuw", 0x383b: "pminud",
              0x383c: "pmaxsb", 0x383e: "pmaxuw", 0x383f: "pmaxud",
              0x3a08: "roundps", 0x3a09: "roundpd", 0x3a0c: "blendps", 0x3a0d: "blendpd",
              0x3a0e: "pblendw", 0x3a40: "dpps", 0x3a41: "dppd"})
NOW = {0xb4: "pfmul", 0x9e: "pfadd", 0x96: "pfrcp", 0xa6: "pfrcpit1", 0xb6: "pfrcpit2",
       0x9a: "pfsub", 0xaa: "pfsubr", 0xae: "pfacc", 0x8a: "pfnacc", 0x8e: "pfpnacc",
       0xa0: "pfcmpgt", 0x90: "pfcmpge", 0xb0: "pfcmpeq", 0x97: "pfrsqrt", 0xa7: "pfrsqit1",
       0xbb: "pswapd", 0x0d: "pi2fd", 0x1d: "pf2id", 0x94: "pfmin", 0xa4: "pfmax"}
CONVERT = {(0, 0x5a): ("cvtps2pd", 64), (0x66, 0x5a): ("cvtpd2ps", 128),
           (0xf2, 0x5a): ("cvtsd2ss", 64), (0xf3, 0x5a): ("cvtss2sd", 32),
           (0xf3, 0xe6): ("cvtdq2pd", 64), (0xf2, 0xe6): ("cvtpd2dq", 128),
           (0x66, 0xe6): ("cvttpd2dq", 128), (0xf3, 0x5b): ("cvttps2dq", 128)}


def escape(buf, p, op):
    if op in (0x38, 0x3a):
        return op << 8 | buf[p], "M" if op == 0x38 else "Mb", p + 1
    return op, {0x0e: "", 0x0f: "Mb"}.get(op), p


def meaning(ins, op, reg, rm, imm, osz, rep):
    if osz == 16 and rep:
        return
    prefix = rep or (0x66 if osz == 16 else 0)
    if op == 0x0e and not prefix:
        ins.why = "femms"
        return
    if rm is None:
        return
    register = rm[0] == "r"
    dst, g, i = ("x", reg), ("r", reg, 32), ("i", imm, 8)

    def src(bits=128):
        return ("x", rm[1]) if register else rm + (bits,)

    def gp(bits):
        return ("r", rm[1], 32) if register else rm + (bits,)

    def take(name, *args):
        ins.why, ins.ops = "sse2 " + name, args

    def move(name, operand, store):
        take(name, *((operand, dst) if store else (dst, operand)))

    if op == 1 and not prefix and reg == 2 and rm == ("r", 0):
        ins.why = "xgetbv"
    elif not prefix and (op in (0x3800, 0x3801, 0x381e) or (op == 0x0f and imm in NOW)):
        take(NOW[imm] if op == 0x0f else EXTRA[op], ("q", reg), ("q", rm[1]) if register else rm + (64,))
    elif op == 0xae and not prefix and not register and reg in (2, 3):
        take("ldmxcsr" if reg == 2 else "stmxcsr", rm + (32,))
    elif (prefix, op) in CONVERT:
        name, bits = CONVERT[prefix, op]
        take(name, dst, src(bits))
    elif op == 0x5b and not rep:
        ins.why = "cvtps2dq" if osz == 16 else "cvtdq2ps"
        ins.ops = dst, src()
    elif prefix in (0x66, 0xf3) and op in (0x6f, 0x7f):
        move("movdqa" if not rep else "movdqu", src(), op == 0x7f)
    elif (prefix, op) in ((0xf3, 0x7e), (0x66, 0xd6)):
        move("movq", src(64), op == 0xd6)
    elif op in (0x7c, 0x7d, 0xd0) and prefix in (0xf2, 0x66):
        take({0x7c: "hadd", 0x7d: "hsub", 0xd0: "addsub"}[op] + ("ps" if rep else "pd"), dst, src())
    elif op == 0x70 and prefix:
        take({0x66: "pshufd", 0xf2: "pshuflw", 0xf3: "pshufhw"}[prefix], dst, src(), i)
    elif prefix in (0x66, 0xf2):
        scalar = prefix == 0xf2
        tail, width = ("sd", 64) if scalar else ("pd", 128)
        if op in (0x10, 0x11):
            move("movsd" if scalar else "movupd", src(width), op == 0x11)
        elif op in ARITH:
            take(ARITH[op] + tail, dst, src(width))
        elif op == 0xc2:
            take("cmp" + tail, dst, src(width), i)
        elif scalar:
            if op == 0x2a:
                take("cvtsi2sd", dst, gp(32))
            elif op in (0x2c, 0x2d):
                take("cvttsd2si" if op == 0x2c else "cvtsd2si", g, src(64))
        elif op in (0x2e, 0x2f):
            take("ucomisd" if op == 0x2e else "comisd", dst, src(64))
        elif op in (0x28, 0x29):
            move("movapd", src(), op == 0x29)
        elif op in (0x12, 0x13, 0x16, 0x17) and not register:
            move("movlpd" if op < 0x16 else "movhpd", src(64), op & 1)
        elif op in (0x14, 0x15):
            take("unpcklpd" if op == 0x14 else "unpckhpd", dst, src())
        elif op in LOGIC:
            take(LOGIC[op][:-1] + "d", dst, src())
        elif op == 0xc6:
            take("shufpd", dst, src(), i)
        elif op in PACKED:
            take(PACKED[op], dst, src())
        elif (op, reg) in SHIFTS and register:
            take(SHIFTS[op, reg], src(), i)
        elif op in (0x6e, 0x7e):
            move("movd", gp(32), op == 0x7e)
        elif op == 0xe7 and not register:
            take("movntdq", src(), dst)
        elif op == 0x50 and register:
            take("movmskpd", g, src())
        elif op in WIDEN:
            take(WIDEN[op], dst, src((64, 32, 16, 64, 32, 64)[op & 7]))
        elif op in (0x3a14, 0x3a15, 0x3a16, 0x3a17):
            take(("pextrb", "pextrw", "pextrd", "extractps")[op & 3], gp((8, 16, 32, 32)[op & 3]), dst, i)
        elif op in (0x3a0a, 0x3a0b, 0x3a21):
            take({0x3a0a: "roundss", 0x3a0b: "roundsd", 0x3a21: "insertps"}[op], dst, src(64 if op == 0x3a0b else 32), i)
        elif op == 0x3a22:
            take("pinsrd", dst, gp(32), i)
        elif op in (0xc4, 0x3a20):
            take("pinsrw" if op == 0xc4 else "pinsrb", dst, gp(16 if op == 0xc4 else 8), i)
        elif op in (0xc5, 0xd7) and register:
            if op == 0xc5:
                take("pextrw", g, src(), i)
            else:
                take("pmovmskb", g, src())
        elif op in EXTRA:
            take(EXTRA[op], dst, src(), *((i,) if op >> 8 == 0x3a else ()))
    if ins.why:
        return
    if osz != 32 or rep == 0xF2 or rm is None:
        return
    scalar = rep == 0xF3
    X = ("x", reg)

    def E(bits):
        return ("x", rm[1]) if rm[0] == "r" else rm + (bits,)

    def set_(mn, *ops):
        ins.mn, ins.ops = mn, ops

    w = 32 if scalar else 128
    if op in (0x10, 0x11):
        set_("movss" if scalar else "movups", *((X, E(w)) if op == 0x10 else (E(w), X)))
    elif op in (0x28, 0x29) and not scalar:
        set_("movaps", *((X, E(128)) if op == 0x28 else (E(128), X)))
    elif op == 0x2B and not scalar and rm[0] == "m":
        set_("movaps", E(128), X)  # movntps: the same store
    elif op in (0x12, 0x16) and not scalar:
        reg_form = rm[0] == "r"
        set_(("movhlps" if op == 0x12 else "movlhps") if reg_form else ("movlps" if op == 0x12 else "movhps"), X, E(64))
    elif op in (0x13, 0x17) and not scalar and rm[0] == "m":
        set_("movlps" if op == 0x13 else "movhps", E(64), X)
    elif op in (0x14, 0x15) and not scalar:
        set_("unpcklps" if op == 0x14 else "unpckhps", X, E(128))
    elif PORT and op in (0x52, 0x53):
        set_(("rcp" if op == 0x53 else "rsqrt") + ("ss" if scalar else "ps"), X, E(w))
    elif op in ARITH:
        set_(ARITH[op] + ("ss" if scalar else "ps"), X, E(w))
    elif op in LOGIC and not scalar:
        set_(LOGIC[op], X, E(128))
    elif op in (0x2E, 0x2F) and not scalar:
        set_("ucomiss" if op == 0x2E else "comiss", X, E(32))
    elif op == 0x2A and scalar:
        set_("cvtsi2ss", X, ("r", rm[1], 32) if rm[0] == "r" else rm + (32,))
    elif op in (0x2C, 0x2D) and scalar:
        set_("cvttss2si" if op == 0x2C else "cvtss2si", ("r", reg, 32), E(32))
    elif op == 0xC2:
        set_("cmpss" if scalar else "cmpps", X, E(w), ("i", imm & 0xFF, 8))
    elif op == 0xC6 and not scalar:
        set_("shufps", X, E(128), ("i", imm & 0xFF, 8))
    elif op == 0x50 and not scalar and rm[0] == "r":
        set_("movmskps", ("r", reg, 32), ("x", rm[1]))
    elif op == 0x18 and rm[0] == "m":
        set_("nop")  # prefetch: no architectural effect
    elif op == 0xAE and reg == 7 and rm[0] == "r":
        set_("nop")  # sfence
