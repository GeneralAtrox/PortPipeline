"""C helper definitions, dependencies and emission order for the Xenon translator."""

HELPERS = {
    "px_fr": "static f64 px_fr(f64 p)\n{\n    f64 m = p < 0.0 ? -p : p;\n"
             "    if (m != 0.0 && m < 1.4012984643248171e-45) return p < 0.0 ? -0.0 : 0.0;\n    return (f64)(f32)p;\n}",
    "px_f2b": "static u64 px_f2b(f64 x)\n{\n    union { f64 d; u64 b; } v;\n    v.d = x;\n    return v.b;\n}",
    "px_b2f": "static f64 px_b2f(u64 x)\n{\n    union { f64 d; u64 b; } v;\n    v.b = x;\n    return v.d;\n}",
    "px_w2f": "static f32 px_w2f(u32 x)\n{\n    union { f32 f; u32 w; } v;\n    v.w = x;\n    return v.f;\n}",
    # lfs / lfsx / lfsu / lfsux: Xenon widens a single exactly, a signalling NaN too (Book I: the fraction is copied, nothing
    # is quieted); C's (f64) of a float is x86 cvtss2sd, which quiets it (7fa00001 came back 7fe00001 in 82e40fe0). The usual
    # path is one compare and the cast. GameCube's px_lfs text, inlined: out of line at /O1 it cost the port
    # +1.75 ms a gameplay frame (lead, 2026-11-14); the rare signalling-NaN path stays in px_b2f.
    "px_lfs": "static __forceinline f64 px_lfs(f32 f)\n{\n    union { f32 f; u32 w; } v;\n    v.f = f;\n"
              "    if ((v.w & 0x7f800000u) == 0x7f800000u && (v.w & 0x7fffffu) != 0u) {\n"
              "        return px_b2f(((u64)(v.w >> 31) << 63) | 0x7ff0000000000000ull | ((u64)(v.w & 0x7fffffu) << 29));\n"
              "    }\n"
              "    return (f64)f;\n}",
    # the 8 stack-argument doublewords of a call, at r1 + 0x50
    "px_sargs": "static void px_sargs(TcArgs *a, u32 ea)\n{\n    int k;\n"
                "    for (k = 0; k < 8; k++) a->s[k] = rd64(ea + 8u * (u32)k);\n}",
    # a whole call's TcArgs in one statement (the short form, for functions near DP's 60 KB cap): r3..r10, f1..f13,
    # then the 8 stack doublewords at ea
    "px_a": ("static void px_a(TcArgs *a, " + ", ".join(f"u64 r{k}" for k in range(3, 11)) + ", "
             + ", ".join(f"f64 f{k}" for k in range(1, 14)) + ", u32 ea)\n{\n    int k;\n"
             + "".join(f"    a->r[{k - 3}] = r{k};\n" for k in range(3, 11))
             + "".join(f"    a->f[{k - 1}] = f{k};\n" for k in range(1, 14))
             + "    for (k = 0; k < 8; k++) a->s[k] = rd64(ea + 8u * (u32)k);\n}"),
    # the same with the 8 stack doublewords given as values
    "px_b": ("static void px_b(TcArgs *a, " + ", ".join(f"u64 r{k}" for k in range(3, 11)) + ", "
             + ", ".join(f"f64 f{k}" for k in range(1, 14)) + ", "
             + ", ".join(f"u64 s{k}" for k in range(8)) + ")\n{\n"
             + "".join(f"    a->r[{k - 3}] = r{k};\n" for k in range(3, 11))
             + "".join(f"    a->f[{k - 1}] = f{k};\n" for k in range(1, 14))
             + "".join(f"    a->s[{k}] = s{k};\n" for k in range(8)) + "}"),
    # PowerPC's NaN result of a two-operand float op (Book I 4.3.2, 4.4): frA's NaN, else frB's, quieted, sign kept; an
    # invalid operation without a NaN operand gives 0x7ff8000000000000 (x86 gives 0xfff8..., and its choice between two
    # NaNs follows the operand order the compiler picked). No preprocessor lines: the judge's lint (core/lint.py R2)
    # allows none in generated C.
    "px_nn": "static f64 px_nn(f64 r, f64 a, f64 b)\n{\n"
             "    if (r != r) return px_b2f(a != a ? px_f2b(a) | 0x0008000000000000ull : b != b ? px_f2b(b) | 0x0008000000000000ull : 0x7ff8000000000000ull);\n"
             "    return r;\n}",
    "px_fadd": "static f64 px_fadd(f64 a, f64 b)\n{\n    return px_nn(a + b, a, b);\n}",
    "px_fsub": "static f64 px_fsub(f64 a, f64 b)\n{\n    return px_nn(a - b, a, b);\n}",
    "px_fmul": "static f64 px_fmul(f64 a, f64 c)\n{\n    return px_nn(a * c, a, c);\n}",
    "px_fdiv": "static f64 px_fdiv(f64 a, f64 b)\n{\n    return px_nn(a / b, a, b);\n}",
    # a / +-0 (sb: the divisor's sign bit): a NaN stays, 0 / 0 is NaN, anything else infinity of the xored sign
    "px_fdz": "static f64 px_fdz(f64 a, u64 sb)\n{\n    u64 x = px_f2b(a);\n    if (a != a) return px_b2f(x | 0x0008000000000000ull);\n"
              "    if ((x << 1) == 0) return px_b2f(0x7ff8000000000000ull);\n"
              "    return px_b2f(((x ^ sb) & 0x8000000000000000ull) | 0x7ff0000000000000ull);\n}",
    # fctiw / fctiwz leave the 750CL's upper word: 0xfff80000, or 0xfff80001 for a negative operand giving 0
    "px_ctiw": "static f64 px_ctiw(f64 b, s32 w)\n{\n    u64 r = 0xfff8000000000000ull | (u32)w;\n"
               "    if (w == 0 && (px_f2b(b) >> 63) != 0) r |= 0x100000000ull;\n    return px_b2f(r);\n}",
    # 1/sqrt(x) by Newton's method from a bit-level first guess (the estimate instructions' table is not modelled).
    # A subnormal is scaled by 2^54 first (exact) and the result by 2^27: the guess reads the exponent bits, which a
    # subnormal does not have (2^-1074 came back 1.09e155, not 4.48e161). Normal inputs take the same path as before.
    "px_rsqrt": "static f64 px_rsqrt(f64 x)\n{\n    f64 y;\n    int k;\n    if (x != x) return px_b2f(px_f2b(x) | 0x0008000000000000ull);\n    if (x < 0.0) return px_b2f(0x7ff8000000000000ull);\n"
                "    if (x == 0.0) return px_b2f((px_f2b(x) & 0x8000000000000000ull) | 0x7ff0000000000000ull);\n"
                "    if (x > 1.7976931348623157e308) return 0.0;\n"
                "    if (x < 2.2250738585072014e-308) return px_rsqrt(x * 18014398509481984.0) * 134217728.0;\n"
                "    y = px_b2f(0x5fe6eb50c7b537a9ull - (px_f2b(x) >> 1));\n"
                "    for (k = 0; k < 6; k++) y = y * (1.5 - 0.5 * x * y * y);\n    return y;\n}",
    # quantized store: scale, clamp to the type's range, truncate toward zero
    "px_quant": "static s32 px_quant(f64 v, f64 m, s32 lo, s32 hi)\n{\n    f64 x = v * m;\n"
                "    if (x != x) return 0;\n    if (x <= (f64)lo) return lo;\n    if (x >= (f64)hi) return hi;\n"
                "    return (s32)x;\n}",
    "px_qsize": "static u32 px_qsize(u32 t)\n{\n    return t == 4u || t == 6u ? 1u : t == 5u || t == 7u ? 2u : 4u;\n}",
    "px_qscale": "static f64 px_qscale(u32 sc)\n{\n    f64 m = 1.0;\n    s32 n = (s32)(sc & 0x3fu);\n    if (n >= 32) n -= 64;\n"
                 "    for (; n > 0; n--) m *= 2.0;\n    for (; n < 0; n++) m *= 0.5;\n    return m;\n}",
    # psq_l through a GQR known only at run time (type in bits 16..18, scale in 24..29)
    "px_dq": "static f64 px_dq(u32 g, u32 ea)\n{\n    u32 t = (g >> 16) & 7u;\n    f64 m = px_qscale(g >> 24);\n"
             "    if (t == 4u) return (f64)(f32)((f64)rd8(ea) / m);\n    if (t == 5u) return (f64)(f32)((f64)rd16(ea) / m);\n"
             "    if (t == 6u) return (f64)(f32)((f64)(s8)rd8(ea) / m);\n    if (t == 7u) return (f64)(f32)((f64)(s16)rd16(ea) / m);\n"
             "    return (f64)rdf32(ea);\n}",
    # psq_st through a GQR known only at run time (type in bits 0..2, scale in 8..13)
    "px_q": "static void px_q(u32 g, u32 ea, f64 v)\n{\n    u32 t = g & 7u;\n    f64 m = px_qscale(g >> 8);\n"
            "    if (t == 4u) wr8(ea, (u8)px_quant(v, m, 0, 255));\n    else if (t == 5u) wr16(ea, (u16)px_quant(v, m, 0, 65535));\n"
            "    else if (t == 6u) wr8(ea, (u8)px_quant(v, m, -128, 127));\n"
            "    else if (t == 7u) wr16(ea, (u16)px_quant(v, m, -32768, 32767));\n    else wrf32d(ea, v);\n}",
}
DEPS = {**{h: ["px_nn", "px_f2b", "px_b2f"] for h in ("px_fadd", "px_fsub", "px_fmul", "px_fdiv")}, "px_nn": ["px_f2b", "px_b2f"],
        "px_fdz": ["px_f2b", "px_b2f"], "px_lfs": ["px_b2f"], "px_ctiw": ["px_f2b", "px_b2f"], "px_rsqrt": ["px_f2b", "px_b2f"], "px_dq": ["px_qscale"],
        "px_q": ["px_qscale", "px_quant"]}
ORDER = ["px_sargs", "px_a", "px_b", "px_fr", "px_f2b", "px_b2f", "px_lfs", "px_w2f", "px_nn", "px_fadd", "px_fsub", "px_fmul", "px_fdiv", "px_fdz", "px_ctiw", "px_rsqrt", "px_quant", "px_qsize", "px_qscale", "px_dq",
         "px_q"]
