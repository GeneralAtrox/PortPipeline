"""MMX instructions to C (decode_mmx.py; docs/XBOX_X86_TARGET.md, "MMX and SSE1"). An mm register is the low 64 bits
of the x87 physical register of the same number, c->st[n].sig, as on the processor (runtime/xb_mmx.h): XB_MMX sets
TOP to 0 and every tag valid after any MMX instruction but emms, XB_MMW writes mm n and sets its sign and exponent
bits to ones, and emms empties every tag. Sources are read before anything is written, so an instruction whose source
is its destination is exact. No MMX instruction changes EFLAGS. Same contract as lift.lift."""
from .decode_sse import NOW, PACKED
from .lift import ALL, NONE, Unsupported, ea, rd, wr

LANE = {"b": 8, "w": 16, "d": 32, "q": 64}
OPS = {"padd": "XB_PADD", "psub": "XB_PSUB", "padds": "XB_PADDS", "psubs": "XB_PSUBS", "paddus": "XB_PADDUS",
       "psubus": "XB_PSUBUS", "pcmpeq": "XB_PCMPEQ", "pcmpgt": "XB_PCMPGT", "pmull": "XB_PMULL", "pmulh": "XB_PMULH",
       "pmulhu": "XB_PMULHU", "pavg": "XB_PAVG", "pminu": "XB_PMINU", "pmaxu": "XB_PMAXU", "pmins": "XB_PMINS",
       "pmaxs": "XB_PMAXS"}
LANEWISE = {"paddb", "paddw", "paddd", "psubb", "psubw", "psubd", "paddsb", "paddsw", "psubsb", "psubsw", "paddusb",
            "paddusw", "psubusb", "psubusw", "pcmpeqb", "pcmpeqw", "pcmpeqd", "pcmpgtb", "pcmpgtw", "pcmpgtd", "pmullw",
            "pmulhw", "pmulhuw", "pavgb", "pavgw", "pminub", "pmaxub", "pminsw", "pmaxsw"}
LOGIC = {"pand": "a & b", "pandn": "~a & b", "por": "a | b", "pxor": "a ^ b"}
SHIFTS = {"psrlw": (0, 16), "psrld": (0, 32), "psrlq": (0, 64), "psraw": (1, 16), "psrad": (1, 32), "psllw": (2, 16),
          "pslld": (2, 32), "psllq": (2, 64)}
PACK = {"packsswb": (16, 0), "packssdw": (32, 0), "packuswb": (16, 1)}
UNPACK = {"punpcklbw": (8, 0), "punpcklwd": (16, 0), "punpckldq": (32, 0), "punpckhbw": (8, 1), "punpckhwd": (16, 1),
          "punpckhdq": (32, 1)}
DONE = "XB_MMX(c);"


XOPS = frozenset(PACKED.values()) | {"movd", "movq", "movdqa", "movdqu", "movntdq", "pshufd",
        "pshuflw", "pshufhw", "psrldq", "pslldq", "pmovmskb", "pextrw", "pinsrw", "pinsrb", "palignr",
        "pmulld", "pcmpistri", "pabsd", "pmaxsd", "pshufb", "phaddw", "ptest", "movmskpd",
        "pmovsxbd", "pmovzxbd", "pinsrd"}


def packed(ins):
    return ins.mn in XOPS and any(o[0] == "x" for o in ins.ops)


def xmm(ins):
    """Snapshot both 64-bit halves before committing an aliased destination."""
    mn, (d, s) = ins.mn, ins.ops[:2]
    imm = ins.ops[2][1] if len(ins.ops) == 3 else 0
    dst = "c->xmm[%d]" % d[1] if d[0] == "x" else None
    if mn == "movd":
        if dst:
            return "xb_xset(%s, %s, 0u);" % (dst, rd(s)), NONE
        return wr(d, "c->xmm[%d][0]" % s[1]), NONE
    if mn == "movq":
        if not dst:
            return "xb_wr64(%s, xb_xhalf(c->xmm[%d]));" % (ea(d), s[1]), NONE
        v = "xb_xhalf(c->xmm[%d])" % s[1] if s[0] == "x" else "xb_rd64(%s)" % ea(s)
        return "xb_xset(%s, %s, 0u);" % (dst, v), NONE
    if mn == "movmskpd":
        x = "c->xmm[%d]" % s[1]
        return wr(d, f"({x}[1] >> 31) | (({x}[3] >> 31) << 1)"), NONE
    if mn in ("pmovsxbd", "pmovzxbd"):
        value = "c->xmm[%d][0]" % s[1] if s[0] == "x" else rd(s)
        return f"xb_pmovbd({dst}, {value}, {128 if mn == 'pmovsxbd' else 0}u);", NONE
    if mn == "pinsrd":
        return f"{dst}[{imm & 3}] = {rd(s)};", NONE
    if mn in ("pinsrw", "pinsrb"):
        bits = 16 if mn == "pinsrw" else 8
        k, shift = divmod((imm * bits) & 127, 32)
        lane, mask = f"{dst}[{k}]", (1 << bits) - 1
        return f"{lane} = ({lane} & ~{mask << shift}u) | (({rd(s)} & {mask}u) << {shift}u);", NONE
    if mn == "pextrw":
        return wr(d, "((c->xmm[%d][%d] >> %du) & 65535u)" % (s[1], imm >> 1 & 3, imm % 2 * 16)), NONE
    load = ""
    if d[0] == "m" or s[0] == "m":
        load = "u32 p = %s; " % ea(s if dst else d)
        if mn not in ("movdqu", "pcmpistri"):
            load += "if (p & 15u) { XB_SAVE(c); xb_trap(c, 0x%xu, 13u); return; } " % ins.addr
    if s[0] == "x":
        b = ["xb_xhalf(c->xmm[%d] + %d)" % (s[1], k) for k in (0, 2)]
    elif s[0] == "i":
        b = ["%du" % s[1]]
    else:
        load += "u64 b0 = xb_rd64(p), b1 = xb_rd64(p + 8u); "
        b = ["b0", "b1"]
    if mn == "pmovmskb":
        return wr(d, "xb_pmovmskb(%s) | (xb_pmovmskb(%s) << 8)" % tuple(b)), NONE
    if dst is None:
        return "{ %sxb_wr64(p, %s); xb_wr64(p + 8u, %s); }" % (load, *b), NONE
    a = ["xb_xhalf(%s + %d)" % (dst, k) for k in (0, 2)]
    if mn == "ptest":
        return ("{ %szf = (u32)(((%s & %s) | (%s & %s)) == 0u); "
                "cf = (u32)(((~%s & %s) | (~%s & %s)) == 0u); of = sf = pf = af = 0; }"
                % (load, a[0], b[0], a[1], b[1], a[0], b[0], a[1], b[1])), (0, ALL, 0, 0)
    if mn == "pcmpistri":
        return ("{ %su32 f = xb_pcmpistri(%s, %s, %s, %du, &ecx); cf = f & 1u; of = f >> 1 & 1u; "
                "zf = f >> 2 & 1u; sf = f >> 3; pf = af = 0; }" % (load, dst, *b, imm)), (0, ALL, 0, 0)
    if mn in ("psrldq", "pslldq", "palignr"):
        if mn != "palignr":
            imm, b = s[1], ["0u", "0u"]
        return "{ %sxb_slide(%s, %s, %s, %du, %du); }" % (
            load, dst, *b, imm, ("psrldq", "pslldq", "palignr").index(mn)), NONE
    if mn == "pshufd":
        return "{ %sxb_shuffle(%s, %s, %s, %du); }" % (load, dst, *b, imm), NONE
    if mn == "pshufb":
        result = ["xb_pshufb(%s, %s, %s, 15u)" % (*a, half) for half in b]
    elif mn == "phaddw":
        result = ["xb_phaddw(%s, %s)" % tuple(pair) for pair in (a, b)]
    elif mn in ("pshuflw", "pshufhw"):
        result = b[:]
        k = int(mn == "pshufhw")
        result[k] = "XB_PSHUFW(%s, %du)" % (b[k], imm)
    elif mn in UNPACK:
        width, high = UNPACK[mn]
        result = ["xb_punpck(%du, %du, %s, %s)" % (width, k, a[high], b[high]) for k in range(2)]
    elif mn in ("punpcklqdq", "punpckhqdq"):
        k = int(mn == "punpckhqdq")
        result = [a[k], b[k]]
    elif mn in PACK:
        result = ["xb_pack(%du, %du, %s, %s)" % (*PACK[mn], *v) for v in (a, b)]
    elif mn in SHIFTS:
        result = ["xb_psh(%du, %du, %s, %s)" % (*SHIFTS[mn], v, b[0]) for v in a]
    elif mn == "pabsd":
        result = ["xb_pabsd(%s)" % v for v in b]
    elif mn in ("movdqa", "movdqu"):
        result = b
    else:
        expr = {"pand": "%s & %s", "pandn": "~%s & %s", "por": "%s | %s", "pxor": "%s ^ %s",
                "pmaddwd": "xb_pmaddwd(%s, %s)", "psadbw": "xb_psadbw(%s, %s)",
                "paddq": "%s + %s", "psubq": "%s - %s", "pmuludq": "(u64)(u32)%s * (u32)%s",
                "pmulld": "xb_pmulld(%s, %s)"}.get(mn)
        if expr is None:
            expr = "xb_pop(%s, %du, %%s, %%s)" % (OPS[mn[:-1]], LANE[mn[-1]])
        result = [expr % pair for pair in zip(a, b)]
    if s[0] == "m":
        load += "(void)b0; (void)b1; "  # even discarded halves must be readable
    return "{ %sxb_xset(%s, %s, %s); }" % (load, dst, *result), NONE


def M(o):
    return "c->st[%d].sig" % o[1]


def src(o):
    """C declaring u64 b = the 64-bit source o (an mm register, or memory of 64 or 32 bits, zero-extended)."""
    if o[0] == "q":
        return "u64 b = %s; " % M(o)
    if o[5] == 32:
        return "u64 b = rd32(%s); " % ea(o)
    return "u64 b = xb_rd64(%s); " % ea(o)


def put(d, expr):
    """C body computing r = expr from a (mm d) and b, then writing mm d."""
    return "u64 a = %s; u64 r = %s; %s XB_MMW(c, %d, r);" % (M(d), expr, DONE, d[1])


def _binary(ins):
    mn, (d, s) = ins.mn, ins.ops[:2]
    if mn in LANEWISE:
        expr = "xb_pop(%s, %du, a, b)" % (OPS[mn[:-1]], LANE[mn[-1]])
    elif mn in LOGIC:
        expr = LOGIC[mn]
    elif mn in SHIFTS:
        kind, w = SHIFTS[mn]
        if s[0] == "i":
            return "{ u64 a = %s; u64 r = xb_psh(%du, %du, a, %du); %s XB_MMW(c, %d, r); }" % (
                M(d), kind, w, s[1], DONE, d[1]), NONE
        expr = "xb_psh(%du, %du, a, b)" % (kind, w)
    elif mn in PACK:
        expr = "xb_pack(%du, %du, a, b)" % PACK[mn]
    elif mn in UNPACK:
        expr = "xb_punpck(%du, %du, a, b)" % UNPACK[mn]
    elif mn == "pmaddwd":
        expr = "xb_pmaddwd(a, b)"
    elif mn == "psadbw":
        expr = "xb_psadbw(a, b)"
    elif mn == "pshufb":
        expr = "xb_pshufb(a, 0u, b, 7u)"
    elif mn == "phaddw":
        expr = "(u32)xb_phaddw(a, 0u) | (xb_phaddw(b, 0u) << 32)"
    elif mn == "pshufw":  # the destination is not read
        return "{ %su64 r = XB_PSHUFW(b, %du); %s XB_MMW(c, %d, r); }" % (src(s), ins.ops[2][1], DONE, d[1]), NONE
    else:
        raise Unsupported(mn)
    return "{ %s%s }" % (src(s), put(d, expr)), NONE


def _move(ins):
    if ins.mn == "emms":
        return "c->fempty = 0xffu;", NONE
    mn, (d, s) = ins.mn, ins.ops
    if d[0] == "q":  # a load: movq mm, mm/m64; movd mm, r/m32 (zero-extended)
        v = M(s) if s[0] == "q" else "xb_rd64(%s)" % ea(s) if mn == "movq" else "(u64)%s" % rd(s)
        return "{ u64 r = %s; %s XB_MMW(c, %d, r); }" % (v, DONE, d[1]), NONE
    if mn == "movq":
        if d[0] == "m":
            return "{ xb_wr64(%s, %s); %s }" % (ea(d), M(s), DONE), NONE
    return "{ %s %s }" % (wr(d, "(u32)%s" % M(s)), DONE), NONE


def _other(ins):
    mn, ops = ins.mn, ins.ops
    d, s = ops[0], ops[1]
    if mn == "pextrw":
        return "{ %s %s }" % (wr(d, "(u32)(%s >> %du) & 0xffffu" % (M(s), 16 * (ops[2][1] & 3))), DONE), NONE
    if mn == "pinsrw":
        k = 16 * (ops[2][1] & 3)
        body = put(d, "(a & ~(0xffffull << %du)) | (b << %du)" % (k, k))
        return "{ u64 b = (u64)(%s & 0xffffu); %s }" % (rd(s), body), NONE
    if mn == "pmovmskb":
        return "{ %s %s }" % (wr(d, "xb_pmovmskb(%s)" % M(s)), DONE), NONE
    if mn == "maskmovq":
        return ("{ u64 v = %s, m = %s; u32 i; for (i = 0; i < 8u; i++) if ((m >> (8u * i + 7u)) & 1u) "
                "wr8(edi + i, (u32)(v >> (8u * i)) & 0xffu); %s }" % (M(d), M(s), DONE)), NONE
    if mn == "cvtpi2ps":  # an mm source makes the x87-to-MMX transition; a memory source does not
        x = "c->xmm[%d]" % d[1]
        return "{ %s%s[0] = xb_cvtsi2ss((u32)b); %s[1] = xb_cvtsi2ss((u32)(b >> 32)); %s}" % (
            src(s), x, x, DONE + " " if s[0] == "q" else ""), NONE
    f = "xb_cvttss2si" if mn == "cvttps2pi" else "xb_cvtss2si"
    if s[0] == "x":
        load = "u32 b0 = c->xmm[%d][0], b1 = c->xmm[%d][1]; " % (s[1], s[1])
    else:
        load = "u32 p = %s; u32 b0 = rd32(p), b1 = rd32(p + 4u); " % ea(s)
    return "{ %su64 r = (u64)%s(b0) | ((u64)%s(b1) << 32); %s XB_MMW(c, %d, r); }" % (load, f, f, DONE, d[1]), NONE


def _now(ins):
    if ins.mn == "femms":
        return "c->ftop = 0; c->fempty = 255u;", NONE
    d, s = ins.ops
    if ins.mn == "pabsd":
        return "{ %s%s XB_MMW(c, %d, xb_pabsd(b)); }" % (src(s), DONE, d[1]), NONE
    op = NOW_OP[ins.mn]
    return "{ %s%s }" % (src(s), put(d, "xb_pf(a, b, %du)" % op)), NONE


NOW_OP = {name: code for code, name in NOW.items()}
HANDLERS = {**{n: _now for n in ("femms", "pabsd", *NOW_OP)},
            **{n: _binary for n in (*LANEWISE, *LOGIC, *SHIFTS, *PACK, *UNPACK, "pmaddwd", "psadbw", "pshufw", "pshufb", "phaddw")},
            **{n: _move for n in ("movq", "movd", "emms")},
            **{n: _other for n in ("pextrw", "pinsrw", "pmovmskb", "maskmovq", "cvtpi2ps", "cvtps2pi", "cvttps2pi")}}
