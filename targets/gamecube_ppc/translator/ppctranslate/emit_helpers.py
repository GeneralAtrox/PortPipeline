"""Static helper bodies and dependency order for the Gekko C emitter."""

HELPERS = {
    "px_fr": "static f64 px_fr(f64 p)\n{\n    f64 m = p < 0.0 ? -p : p;\n"
             "    if (m != 0.0 && m < 1.4012984643248171e-45) return p < 0.0 ? -0.0 : 0.0;\n    return (f64)(f32)p;\n}",
    "px_f2b": "static u64 px_f2b(f64 x)\n{\n    union { f64 d; u64 b; } v;\n    v.d = x;\n    return v.b;\n}",
    "px_b2f": "static f64 px_b2f(u64 x)\n{\n    union { f64 d; u64 b; } v;\n    v.b = x;\n    return v.d;\n}",
    "px_w2f": "static f32 px_w2f(u32 x)\n{\n    union { f32 f; u32 w; } v;\n    v.w = x;\n    return v.f;\n}",
    # lfs / psq_l: the 750CL widens a single exactly, a signalling NaN too (C's conversion would quiet it)
    "px_lfs": "static f64 px_lfs(f32 f)\n{\n    union { f32 f; u32 w; } v;\n    v.f = f;\n"
              "    if ((v.w & 0x7f800000u) == 0x7f800000u && (v.w & 0x7fffffu) != 0u)\n"
              "        return px_b2f(((u64)(v.w >> 31) << 63) | 0x7ff0000000000000ull | ((u64)(v.w & 0x7fffffu) << 29));\n"
              "    return (f64)f;\n}",
    # fdiv / fdivs: an invalid division (0/0, inf/inf) gives the 750CL's default NaN, +0x7ff8000000000000; x86's is
    # negative (0xfff8...). A NaN operand propagates with its sign on both. No Skies verdict turned on it: a
    # general-correctness fix that the unit test holds (DefaultNaN).
    "px_fdiv": "static f64 px_fdiv(f64 a, f64 b)\n{\n    f64 r = a / b;\n    if (r == r) return r;\n"
               "    if (a == a && b == b) return px_b2f(0x7ff8000000000000ull);\n"
               "    return px_b2f(px_f2b(a != a ? a : b) | 0x0008000000000000ull);\n}",
    # fadd / fsub / fmul and the fused ops: an invalid operation (inf - inf, 0 * inf) gives the 750CL's default NaN,
    # +0x7ff8...; x86's is negative. Skies 801231f8: frsqrte(inf) = 0, then inf * 0 in the Newton steps reached a call
    # as 0xffc00000 where the original passes 0x7fc00000. A NaN operand propagates with its sign on both.
    # With two NaN operands the 750CL (TcNaN.arith) takes frA's, quieted; MSVC may swap a commutative op's operands
    # and x86 then gives frB's (tests/test_gc_nan.py RuntimeNaN): the NaN is picked explicitly.
    "px_fadd": "static f64 px_fadd(f64 a, f64 b)\n{\n    f64 r = a + b;\n    if (r == r) return r;\n"
               "    if (a == a && b == b) return px_b2f(0x7ff8000000000000ull);\n"
               "    return px_b2f(px_f2b(a != a ? a : b) | 0x0008000000000000ull);\n}",
    "px_fsub": "static f64 px_fsub(f64 a, f64 b)\n{\n    f64 r = a - b;\n    if (r == r) return r;\n"
               "    if (a == a && b == b) return px_b2f(0x7ff8000000000000ull);\n"
               "    return px_b2f(px_f2b(a != a ? a : b) | 0x0008000000000000ull);\n}",
    "px_fmul": "static f64 px_fmul(f64 a, f64 b)\n{\n    f64 r = a * b;\n    if (r == r) return r;\n"
               "    if (a == a && b == b) return px_b2f(0x7ff8000000000000ull);\n"
               "    return px_b2f(px_f2b(a != a ? a : b) | 0x0008000000000000ull);\n}",
    # fmadd / fmsub with a NaN operand: the first NaN of frA, frB, frC (the fields), quieted (TcNaN.arith, the 750CL);
    # x86 takes the product's (frC) before the addend's (frB). Skies 80285fd8 (tc_ppc.c fused_nan).
    "px_fmadd": "static f64 px_fmadd(f64 a, f64 c, f64 b)\n{\n    f64 r = a * c + b;\n    if (r == r) return r;\n"
                "    if (a == a && b == b && c == c) return px_b2f(0x7ff8000000000000ull);\n"
                "    return px_b2f(px_f2b(a != a ? a : b != b ? b : c) | 0x0008000000000000ull);\n}",
    "px_fmsub": "static f64 px_fmsub(f64 a, f64 c, f64 b)\n{\n    f64 r = a * c - b;\n    if (r == r) return r;\n"
                "    if (a == a && b == b && c == c) return px_b2f(0x7ff8000000000000ull);\n"
                "    return px_b2f(px_f2b(a != a ? a : b != b ? b : c) | 0x0008000000000000ull);\n}",
    # fnmadd / fnmsub: the 750CL negates the fused result unless it is a NaN, which keeps its sign
    "px_fnm": "static f64 px_fnm(f64 x)\n{\n    return x != x ? x : -x;\n}",
    # fctiw / fctiwz leave the 750CL's upper word: 0xfff80000, or 0xfff80001 for a negative operand giving 0
    "px_ctiw": "static f64 px_ctiw(f64 b, s32 w)\n{\n    u64 r = 0xfff8000000000000ull | (u32)w;\n"
               "    if (w == 0 && (px_f2b(b) >> 63) != 0) r |= 0x100000000ull;\n    return px_b2f(r);\n}",
    # 1/sqrt(x) by Newton's method from a bit-level first guess (the estimate instructions' table is not modelled)
    "px_rsqrt": "static f64 px_rsqrt(f64 x)\n{\n    f64 y;\n    int k;\n    if (x != x || x < 0.0) return px_b2f(0x7ff8000000000000ull);\n"
                "    if (x == 0.0) return px_b2f((px_f2b(x) & 0x8000000000000000ull) | 0x7ff0000000000000ull);\n"
                "    if (x > 1.7976931348623157e308) return 0.0;\n"
                "    y = px_b2f(0x5fe6eb50c7b537a9ull - (px_f2b(x) >> 1));\n"
                "    for (k = 0; k < 6; k++) y = y * (1.5 - 0.5 * x * y * y);\n    return y;\n}",
    # quantized store: round to single, scale, clamp to the type's range, truncate toward zero; a NaN gives 0
    "px_quant": "static s32 px_quant(f64 v, f64 m, s32 lo, s32 hi)\n{\n    f64 x = (f64)(f32)v * m;\n"
                "    if (x != x) return 0;\n    if (x <= (f64)lo) return lo;\n    if (x >= (f64)hi) return hi;\n"
                "    return (s32)x;\n}",
    "px_qsize": "static u32 px_qsize(u32 t)\n{\n    return t == 4u || t == 6u ? 1u : t == 5u || t == 7u ? 2u : 4u;\n}",
    "px_qscale": "static f64 px_qscale(u32 sc)\n{\n    return ppc_qscale(sc);\n}",
    # psq_l through a GQR known only at run time (type in bits 16..18, scale in 24..29)
    "px_dq": "static f64 px_dq(u32 g, u32 ea)\n{\n    u32 t = (g >> 16) & 7u;\n    f64 m = px_qscale(g >> 24);\n"
             "    if (t == 4u) return (f64)(f32)((f64)rd8(ea) / m);\n    if (t == 5u) return (f64)(f32)((f64)rd16(ea) / m);\n"
             "    if (t == 6u) return (f64)(f32)((f64)(s8)rd8(ea) / m);\n    if (t == 7u) return (f64)(f32)((f64)(s16)rd16(ea) / m);\n"
             "    return px_lfs(rdf32(ea));\n}",
    # psq_st through a GQR known only at run time (type in bits 0..2, scale in 8..13)
    "px_q": "static void px_q(u32 g, u32 ea, f64 v)\n{\n    u32 t = g & 7u;\n    f64 m = px_qscale(g >> 8);\n"
            "    if (t == 4u) wr8(ea, (u8)px_quant(v, m, 0, 255));\n    else if (t == 5u) wr16(ea, (u16)px_quant(v, m, 0, 65535));\n"
            "    else if (t == 6u) wr8(ea, (u8)px_quant(v, m, -128, 127));\n"
            "    else if (t == 7u) wr16(ea, (u16)px_quant(v, m, -32768, 32767));\n    else wrf32d(ea, v);\n}",
}
# the dense form (Emitter.dense): a call with only r3.. arguments, and a chain of loads at fixed offsets
for _k in range(4):
    _ps = "".join(f", u32 x{j}" for j in range(_k))
    _set = "".join(f"\n    a.r[{j}] = x{j};" for j in range(_k))
    for _n, _t, _f in (("px_c", "u32", "tc_call"), ("px_cf", "f64", "tc_callf")):
        HELPERS[f"{_n}{_k}"] = f"static {_t} {_n}{_k}(u32 t{_ps})\n{{\n    TcArgs a = {{0}};{_set}\n    return {_f}(t, &a);\n}}"
HELPERS["px_s2w"] = "static u32 px_s2w(f32 f)\n{\n    union { f32 f; u32 w; } v;\n    v.f = f;\n    return v.w;\n}"
HELPERS["px_l2"] = "static u32 px_l2(u32 p, u32 a, u32 b)\n{\n    return rd32(rd32(p + a) + b);\n}"
HELPERS["px_l3"] = "static u32 px_l3(u32 p, u32 a, u32 b, u32 c)\n{\n    return rd32(rd32(rd32(p + a) + b) + c);\n}"
DEPS = {**{f"px_f{k}": ["px_f2b", "px_b2f"] for k in ("div", "add", "sub", "mul", "madd", "msub")},
        "px_ctiw": ["px_f2b", "px_b2f"], "px_rsqrt": ["px_f2b", "px_b2f"], "px_lfs": ["px_b2f"],
        "px_dq": ["px_qscale", "px_lfs", "px_b2f"],
        "px_q": ["px_qscale", "px_quant"]}
ORDER = ["px_fr", "px_f2b", "px_b2f", "px_lfs", "px_w2f", "px_fdiv", "px_fadd", "px_fsub", "px_fmul", "px_fmadd", "px_fmsub",
         "px_fnm", "px_ctiw", "px_rsqrt", "px_quant", "px_qsize", "px_qscale", "px_dq",
         "px_q", "px_s2w", "px_l2", "px_l3"] + [f"px_c{k}" for k in range(4)] + [f"px_cf{k}" for k in range(4)]
