"""SSE1 instructions to C (docs/XBOX_X86_TARGET.md, "MMX and SSE1"). The eight xmm registers are four u32 lanes each
in XbCpu, reached through c; arithmetic goes through runtime/xb_sse.h, which spells out the processor's NaN, min/max
and conversion rules. Sources are read into locals before any lane is written, so an instruction whose source is
its destination is exact. Same contract as lift.lift."""
from . import lift_avx, lift_simd
from . import lift as _l  # _l.PLANT: the planted-fault check (lift.py)
from .lift import ALL, NONE, ea, rd, wr

FN = {"add": "xb_addss", "sub": "xb_subss", "mul": "xb_mulss", "div": "xb_divss", "min": "xb_minss", "max": "xb_maxss"}
LOGIC = {"andps": "%s & %s", "andnps": "~%s & %s", "orps": "%s | %s", "xorps": "%s ^ %s"}


def X(o, k):
    return "c->xmm[%d][%d]" % (o[1], k)


def _src(o, lanes, name="b"):
    """C declaring name<k> = lane k of source o for each k in lanes."""
    if o[0] == "x":
        return "u32 %s; " % ", ".join("%s%d = %s" % (name, k, X(o, k)) for k in lanes)
    return "u32 p = %s; u32 %s; " % (ea(o), ", ".join(
        "%s%d = rd32(p%s)" % (name, k, " + %du" % (4 * (k - lanes[0])) if k != lanes[0] else "") for k in lanes))


def _one(o):
    return X(o, 0) if o[0] == "x" else "rd32(%s)" % ea(o)


def lift(ins):
    mn, ops = ins.mn, ins.ops
    d, s = ops[0], ops[1]
    if mn == "movss":
        if d[0] == "x" and s[0] == "x":
            return "%s = %s;" % (X(d, 0), X(s, 0)), NONE
        if d[0] == "x" and _l.PLANT == "movss-upper":
            return "%s = rd32(%s);" % (X(d, 0), ea(s)), NONE
        if d[0] == "x":
            return "{ u32 t = rd32(%s); %s = t; %s = %s = %s = 0; }" % (ea(s), X(d, 0), X(d, 1), X(d, 2), X(d, 3)), NONE
        return "wr32(%s, %s);" % (ea(d), X(s, 0)), NONE
    if mn in ("movaps", "movups", "movlps", "movhps"):
        lanes = (0, 1, 2, 3) if mn in ("movaps", "movups") else (0, 1) if mn == "movlps" else (2, 3)
        if d[0] == "x":
            if s[0] == "m":  # a memory source always starts at its own address
                load = "u32 p = %s; u32 %s; " % (ea(s), ", ".join(
                    "b%d = rd32(p%s)" % (k, " + %du" % (4 * i) if i else "") for i, k in enumerate(lanes)))
            else:
                load = _src(s, lanes)
            return "{ %s%s }" % (load, " ".join("%s = b%d;" % (X(d, k), k) for k in lanes)), NONE
        return "{ u32 p = %s; %s }" % (ea(d), " ".join(
            "wr32(p%s, %s);" % (" + %du" % (4 * i) if i else "", X(s, k)) for i, k in enumerate(lanes))), NONE
    if mn in ("movhlps", "movlhps"):
        a, b = ((0, 1), (2, 3)) if mn == "movhlps" else ((2, 3), (0, 1))
        return "{ u32 b0 = %s, b1 = %s; %s = b0; %s = b1; }" % (X(s, b[0]), X(s, b[1]), X(d, a[0]), X(d, a[1])), NONE
    if mn in ("unpcklps", "unpckhps"):
        lo = 0 if mn == "unpcklps" else 2
        return "{ %s%s%s = a%d; %s = b%d; %s = a%d; %s = b%d; }" % (
            _src(s, (lo, lo + 1)) if s[0] == "x" else "u32 p = %s; u32 b%d = rd32(p + %du), b%d = rd32(p + %du); " % (
                ea(s), lo, 4 * lo, lo + 1, 4 * lo + 4),
            "u32 a%d = %s, a%d = %s; " % (lo, X(d, lo), lo + 1, X(d, lo + 1)),
            X(d, 0), lo, X(d, 1), lo, X(d, 2), lo + 1, X(d, 3), lo + 1), NONE
    if mn == "shufps":
        i = ops[2][1]
        pick = (i & 3, (i >> 2) & 3, (i >> 4) & 3, i >> 6)
        sa, sb = sorted(set(pick[:2])), sorted(set(pick[2:]))
        if s[0] == "x":
            load = _src(s, sb)
        else:
            load = "u32 p = %s; u32 %s; " % (ea(s), ", ".join("b%d = rd32(p + %du)" % (k, 4 * k) for k in sb))
        return "{ %su32 %s; %s = a%d; %s = a%d; %s = b%d; %s = b%d; }" % (
            load, ", ".join("a%d = %s" % (k, X(d, k)) for k in sa),
            X(d, 0), pick[0], X(d, 1), pick[1], X(d, 2), pick[2], X(d, 3), pick[3]), NONE
    if mn in LOGIC:
        return "{ %s%s }" % (_src(s, (0, 1, 2, 3)), " ".join(
            "%s = %s;" % (X(d, k), LOGIC[mn] % (X(d, k), "b%d" % k)) for k in range(4))), NONE
    if mn in ("rcpss", "rcpps", "rsqrtss", "rsqrtps"):
        lanes = (0,) if mn.endswith("ss") else (0, 1, 2, 3)
        body = " ".join("%s = xb_u(_mm_cvtss_f32(_mm_rcp_ss(_mm_set_ss(xb_f(b%d)))));" % (X(d, k), k)
                        for k in lanes)
        if mn.startswith("rsqrt"):
            body = body.replace("_mm_rcp_ss", "_mm_rsqrt_ss")
        return "{ %s%s }" % (_src(s, lanes), body), NONE
    if mn in ("minss", "minps", "maxss", "maxps") and _l.PLANT != "minmax-order":
        return _wide(ins)
    if mn[:-2] in FN or mn[:-2] == "sqrt":
        lanes = (0,) if mn.endswith("ss") else (0, 1, 2, 3)
        if mn[:-2] == "sqrt":
            body = " ".join("%s = xb_sqrtss(b%d);" % (X(d, k), k) for k in lanes)
        else:
            swap = _l.PLANT == "minmax-order" and mn[:3] in ("min", "max")
            body = " ".join("%s = %s(%s);" % (X(d, k), FN[mn[:-2]], ("b%d, %s" if swap else "%s, b%d") % (
                (k, X(d, k)) if swap else (X(d, k), k))) for k in lanes)
        return "{ %s%s }" % (_src(s, lanes), body), NONE
    if mn in ("comiss", "ucomiss") and _l.PLANT == "comiss-nan":
        return ("{ float x = xb_f(%s), y = xb_f(%s); zf = (u32)(x == y); pf = 0; cf = (u32)(x < y); of = 0; sf = 0; "
                "af = 0; }" % (X(d, 0), _one(s))), (0, ALL, 0, 0)
    if mn in ("comiss", "ucomiss", "cmpss", "cmpps", "cvttss2si", "cvtss2si", "cvtps2dq"):
        return _wide(ins)
    if mn == "cvtdq2ps":
        return "{ %s%s }" % (_src(s, range(4)), " ".join(
            "%s = xb_cvtsi2ss(b%d);" % (X(d, k), k) for k in range(4))), NONE
    if mn == "cvtsi2ss":
        return "%s = xb_cvtsi2ss(%s);" % (X(d, 0), rd(s)), NONE
    assert mn == "movmskps", mn
    return wr(d, " | ".join("((%s >> 31) << %d)" % (X(s, k), k) for k in range(4))), NONE


HANDLERS = {n: lift for n in (
    "rcpss", "rcpps", "rsqrtss", "rsqrtps", "movss", "movaps", "movups", "movlps", "movhps", "movhlps", "movlhps", "unpcklps", "unpckhps", "shufps", "andps",
    "andnps", "orps", "xorps", "comiss", "ucomiss", "cvtdq2ps", "cvtps2dq", "cvtsi2ss", "cvttss2si", "cvtss2si", "cmpss", "cmpps", "movmskps",
    *(a + b for a in ("add", "sub", "mul", "div", "min", "max", "sqrt") for b in ("ss", "ps")))}


PREDICATES = ("eq", "lt", "le", "unord", "neq", "nlt", "nle", "ord")
DOUBLE = {a + b for a in (*FN, "sqrt", "cmp") for b in ("sd", "pd")}
CONVERSIONS = {"cvtps2dq": "_mm_castsi128_pd(_mm_cvtps_epi32(_mm_castpd_ps(b)))",
               "cvtsd2ss": "_mm_castps_pd(_mm_cvtsd_ss(_mm_castpd_ps(a), b))",
               "cvtss2sd": "_mm_cvtss_sd(a, _mm_castpd_ps(b))",
               "cvtps2pd": "_mm_cvtps_pd(_mm_castpd_ps(b))",
               "cvtpd2ps": "_mm_castps_pd(_mm_cvtpd_ps(b))",
               "cvtdq2pd": "_mm_cvtepi32_pd(_mm_castpd_si128(b))",
               "cvtpd2dq": "_mm_castsi128_pd(_mm_cvtpd_epi32(b))",
               "cvttpd2dq": "_mm_castsi128_pd(_mm_cvttpd_epi32(b))",
               "cvttps2dq": "_mm_castsi128_pd(_mm_cvttps_epi32(_mm_castpd_ps(b)))"}


def _wide(ins):
    mn, ops = ins.mn, ins.ops
    gp = "XB_SAVE(c); xb_trap(c, 0x%xu, 13u); return;" % ins.addr
    if mn == "xgetbv":  # XCR0: guest saves x87 and SSE. No AVX register file.
        return f"if (ecx) {{ {gp} }} eax = 3u; edx = 0;", NONE
    if mn == "stmxcsr":
        return wr(ops[0], "c->mxcsr"), NONE
    if mn == "ldmxcsr":
        return f"{{ u32 v = {rd(ops[0])}; if (v >> 16) {{ {gp} }} c->mxcsr = v; }}", NONE
    d, s = ops[:2]
    mem = d if d[0] == "m" else s if s[0] == "m" else None
    code = ""
    if mem:
        code = f"u32 p = {ea(mem)}; "
        if mem[5] == 128 and mn != "movupd":
            code += f"if (p & 15u) {{ {gp} }} "
    if d[0] == "m":
        start = 2 if mn == "movhpd" else 0
        body = " ".join(f"wr32(p + {4*k}u, {X(s, k+start)});" for k in range(d[5] // 32))
        return "{ " + code + body + " }", NONE
    if s[0] == "m":
        vals = ", ".join(f"rd32(p + {4*k}u)" for k in range(s[5] // 32))
        code += "u32 v[4] = {" + vals + "}; "
        src = "v"
    elif s[0] == "x":
        src = f"c->xmm[{s[1]}]"
    else:
        src = None
    dst = f"c->xmm[{d[1]}]"
    if mn.startswith("mov"):
        start = 2 if mn == "movhpd" else 0
        n = 2 if mn in ("movlpd", "movhpd") or (mn == "movsd" and not mem) else 4
        return "{ " + code + " ".join(f"{dst}[{start+k}] = {src}[{k}];" for k in range(n)) + " }", NONE
    logic = mn in ("unpcklpd", "unpckhpd", "shufpd", "andpd", "andnpd", "orpd", "xorpd")
    # Keep intrinsic operands and results inside the MXCSR interval, even under /O2.
    if not logic:
        code += "u32 saved = xb_mx_begin(c); "
    vec = "__m128d" if logic else "XbMxVector"
    if src and mn != "cvtsi2sd":
        code += f"{vec} b = xb_pd({src}); "
    if d[0] == "x" and mn != "sqrtpd" and (mn not in CONVERSIONS or mn in ("cvtsd2ss", "cvtss2sd")):
        code += f"{vec} a = xb_pd({dst}); "
    flags, end = NONE, ""
    if logic:
        if mn == "shufpd":
            expr = f"_mm_shuffle_pd(a, b, {ops[2][1] & 3})"
        else:
            op = {"andnpd": "andnot", "unpcklpd": "unpacklo", "unpckhpd": "unpackhi"}.get(mn, mn[:-2])
            expr = f"_mm_{op}_pd(a, b)"
        return "{ " + code + f"xb_putpd({dst}, {expr}); }}", NONE
    if mn in ("comisd", "ucomisd", "comiss", "ucomiss"):
        compare = "xb_compare_ps" if mn.endswith("ss") else "xb_compare_pd"
        code += f"XbMxWord f = {compare}(a, b, {int(mn.startswith('com'))}u); "
        end = "cf = f & 1u; pf = (f >> 2) & 1u; zf = f >> 6; of = sf = af = 0;"
        flags = (0, ALL, 0, 0)
    elif d[0] == "r":
        arg = "_mm_castpd_ps(b)" if "ss" in mn else "b"
        code += f"XbMxWord result = (u32)_mm_{mn[:-3]}_si32({arg}); "
        end = wr(d, "result")
    else:
        if mn in CONVERSIONS:
            expr = CONVERSIONS[mn]
        elif mn == "cvtsi2sd":
            expr = "_mm_cvtsi32_sd(a, (s32)%s)" % ("v[0]" if mem else rd(s))
        elif mn == "haddps":
            # SSE2 host baseline. Interleave even and odd lanes from the original operands.
            code += "__m128 x = _mm_castpd_ps(a), y = _mm_castpd_ps(b); "
            expr = "_mm_castps_pd(_mm_add_ps(_mm_shuffle_ps(x,y,0x88), _mm_shuffle_ps(x,y,0xdd)))"
        elif mn == "sqrtpd":
            expr = "_mm_sqrt_pd(b)"
        else:
            op = mn[:-2] + (PREDICATES[ops[2][1] & 7] if mn.startswith("cmp") else "")
            if mn.endswith(("ss", "ps")):
                expr = f"_mm_castps_pd(_mm_{op}_{mn[-2:]}(_mm_castpd_ps(a), _mm_castpd_ps(b)))"
            else:
                expr = f"_mm_{op}_{mn[-2:]}(a, b)"
        code += f"XbMxVector result = {expr}; "
        end = f"xb_putpd({dst}, result);"
        if mn == "haddps":
            # ADDPS may be commuted. HADDPS selects the even lane's
            # payload when both inputs are NaNs, including a signaling NaN.
            end = ("{ u32 sum[4], first[4]; xb_putpd(sum, result); "
                   "xb_putpd(first, _mm_castps_pd(_mm_shuffle_ps(x, y, 0x88))); "
                   "for (u32 i = 0; i < 4; ++i) if (xb_isnan(first[i])) sum[i] = first[i] | 0x400000u; "
                   f"memcpy({dst}, sum, 16); }}")
        if mn[:-2] in ("add", "mul"):
            end = f"xb_put_arith({dst}, result, {1 if mn.endswith('sd') else 2}u);"
    code += "if (xb_mx_end(c, saved)) { XB_SAVE(c); xb_trap(c, 0x%xu, 19u); return; } " % ins.addr
    return "{ " + code + end + " }", flags


HANDLERS.update(dict.fromkeys(lift_simd.NAMES, lift_simd.lift))
HANDLERS.update(dict.fromkeys(lift_avx.NAMES, lift_avx.lift))
HANDLERS.update({n: _wide for n in (*DOUBLE, *CONVERSIONS, "cvtsi2sd", "cvtsd2si", "cvttsd2si",
    "ucomisd", "comisd", "movsd", "movupd", "movapd", "movlpd", "movhpd", "unpcklpd", "unpckhpd", "shufpd",
    "andpd", "andnpd", "orpd", "xorpd", "ldmxcsr", "stmxcsr", "xgetbv", "haddps")})
