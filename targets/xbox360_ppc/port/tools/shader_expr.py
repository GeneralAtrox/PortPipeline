"""Xenos ALU operand selection and HLSL expressions for shader_program."""
from shader_decode import bits

COMP = "xyzw"
VEC_EXPR = {
    0: "{a} + {b}", 1: "xm({a}, {b})", 2: "max({a}, {b})", 3: "min({a}, {b})", 4: "(float4)({a} == {b})",
    5: "(float4)({a} > {b})", 6: "(float4)({a} >= {b})", 7: "(float4)({a} != {b})", 8: "frac({a})", 9: "trunc({a})",
    10: "floor({a})", 11: "xb_mad({a}, {b}, {c})", 19: "(float4)max(max({a}.x, {a}.y), max({a}.z, {a}.w))",
    12: "float4(({a}.x == 0.0) ? {b}.x : {c}.x, ({a}.y == 0.0) ? {b}.y : {c}.y, ({a}.z == 0.0) ? {b}.z : {c}.z, ({a}.w == 0.0) ? {b}.w : {c}.w)",
    13: "float4(({a}.x >= 0.0) ? {b}.x : {c}.x, ({a}.y >= 0.0) ? {b}.y : {c}.y, ({a}.z >= 0.0) ? {b}.z : {c}.z, ({a}.w >= 0.0) ? {b}.w : {c}.w)",
    14: "float4(({a}.x > 0.0) ? {b}.x : {c}.x, ({a}.y > 0.0) ? {b}.y : {c}.y, ({a}.z > 0.0) ? {b}.z : {c}.z, ({a}.w > 0.0) ? {b}.w : {c}.w)",
    15: "(float4)xb_dot({a}, {b}, 0)", 16: "(float4)xb_dot(float4({a}.xyz, 0), float4({b}.xyz, 0), 0)",
    17: "(float4)xb_dot(float4({a}.xy, 0, 0), float4({b}.xy, 0, 0), {c}.x)", 18: "xb_cube({a})",
}
# scalar operations written so far: (operands used, expression); a and b are two components of the third source: a its last
# swizzle slot, b its first; ps the previous scalar result. The constant forms (42..47) read a from the third source, a
# constant, and b from a temporary whose number is in the swizzle's middle bits, the third source's select and the opcode's
# low bit: the UI's font shader 8203b9e0, MUL_CONST_0 with c1 (ColorFactor) and swizzle 0, is c1.w * r0.x, its colour's
# alpha by the texture's alpha that TFETCH put in r0.x.
SCA_EXPR = {
    0: (2, "{a} + {b}"), 1: (1, "{a} + ps"), 2: (2, "xs({a}, {b})"), 3: (1, "xs({a}, ps)"), 5: (2, "max({a}, {b})"),
    # MUL_PREV2s implements the lit exponent guard (Xenia ucode.h, kMulsPrev2).
    # Inspect the exponent bits so fast-math cannot optimise away the finite tests.
    4: (2, "(asuint(ps) == 0xff7fffffu || (asuint(ps) & 0x7fffffffu) >= 0x7f800000u || "
           "(asuint({b}) & 0x7fffffffu) >= 0x7f800000u || ({b}) <= 0.0) ? asfloat(0xff7fffffu) : xs({a}, ps)"),
    6: (2, "min({a}, {b})"), 11: (1, "frac({a})"), 12: (1, "trunc({a})"), 13: (1, "floor({a})"), 19: (1, "1.0 / {a}"),
    25: (2, "{a} - {b}"), 26: (1, "{a} - ps"), 40: (1, "sqrt({a})"), 42: (2, "xs({a}, {b})"), 43: (2, "xs({a}, {b})"),
    44: (2, "{a} + {b}"), 45: (2, "{a} + {b}"), 46: (2, "{a} - {b}"), 47: (2, "{a} - {b}"), 50: (0, None),
    7: (1, "({a} == 0.0) ? 1.0 : 0.0"), 8: (1, "({a} > 0.0) ? 1.0 : 0.0"), 9: (1, "({a} >= 0.0) ? 1.0 : 0.0"),
    10: (1, "({a} != 0.0) ? 1.0 : 0.0"), 14: (1, "exp2({a})"), 15: (1, "max(log2({a}), -3.402823466e+38)"), 16: (1, "log2({a})"),
    17: (1, "clamp(1.0 / {a}, -3.402823466e+38, 3.402823466e+38)"), 20: (1, "xb_rsqc({a})"),
    22: (1, "rsqrt({a})"), 48: (1, "xb_sin({a})"), 49: (1, "xb_cos({a})"),
    # MOVAs and MOVA_FLOORs load the address register a0 from a, rounded to nearest or floored and clamped to -256..255, and give that
    # value as the scalar result (Xenia ucode.h kMovas/kMovasFloor). The load happens after this instruction's sources are read, so a
    # relative constant in the same instruction still sees the old a0. Too Human's foliage vertex shaders fb836ea3 and f6e52b02 (leaf
    # clusters, wind matrices) read c[a0 + n]: refused, their draws were skipped, 80,000 in the user's run of 2026-11-12
    23: (1, "clamp(floor({a} + 0.5), -256.0, 255.0)"), 24: (1, "clamp(floor({a}), -256.0, 255.0)"),
}
MOVA_SCA = (23, 24)
# Kills (Xenia ucode.h kKillEq.. / kKillsEq..): the vector forms compare a and b lane by lane and kill the pixel when any lane holds, giving
# 1 or 0 in every lane; the scalar forms test a against 0 (or 1 for KILLONEs) and give 1 or 0. Before 2026-11-15 a vector kill with no lanes
# written was dropped and a scalar kill refused, so Too Human's leaves (pixel shader f9c3df8d, KILLGTv on c254.y > r0.y) drew as opaque
# cards and 4762 of its 11962 shader containers lost their cut-outs. The discard is applied when xb_gam.z is set: the runtime's
# XB_SHADER_KILL (on; =0 draws every pixel, the old picture, as an answer key; xb_gpu_draw.h kit constants)
KILL_VEC = {24: "==", 25: ">", 26: ">=", 27: "!="}
KILL_SCA = (35, 36, 37, 38, 39)
SCA_EXPR.update({35: (1, "({a} == 0.0) ? 1.0 : 0.0"), 36: (1, "({a} > 0.0) ? 1.0 : 0.0"), 37: (1, "({a} >= 0.0) ? 1.0 : 0.0"),
                 38: (1, "({a} != 0.0) ? 1.0 : 0.0"), 39: (1, "({a} == 1.0) ? 1.0 : 0.0")})
MAXA_VEC = 29   # MAXAv: max(a, b), and a0 from a.w rounded to nearest (Xenia ucode.h kMaxA); shader_decode names it MOVAv


def swz_comps(sw):
    return [(i + bits(sw, 2 * i, 2)) & 3 for i in range(4)]


def const_rel(a, i):
    """Whether source i, a constant, is addressed relative: the instruction's first constant source by its c0 bit, the second by its
    c1 bit (Xenia shader_translator.cc ParseAluInstruction). With the absolute-address bit the index is a0 + n; without it, the loop
    counter aL, which is 0 here because loops are refused."""
    k = sum(1 for j in range(i) if not a["sel"][j])
    return bool(a["c1_rel"] if k else a["c0_rel"]), bool(a["addr_abs"])


def operand(a, i, const, reads):
    """The source i of an arithmetic instruction: (register text without swizzle, swizzle components, negated). The
    (register, component) pairs it reads from temporaries are added to `reads`."""
    reg = a["reg"][i]
    sw = swz_comps(a["swz"][i])
    if a["sel"][i]:
        # Bit 6 makes the register relative to the loop index aL (COGBox ucode.cpp 231-233, as Xenia), which is 0 outside a loop
        # (COGBox hlsl.cpp 1447, 1302); this converter refuses loops, so it is the register itself. 818 of Too Human's run-time pixel
        # shaders read one, among them fcc03901, f248feda and fb7a378b, whose draws were skipped (4,000 in 150 s, MAGNUS, 2026-11-07)
        text = "r%d" % (reg & 0x3F)
        for c in sw:
            reads.add((reg & 0x3F, c))
        if reg & 0x80:
            text = "abs(%s)" % text
    else:
        rel, via_a0 = const_rel(a, i)
        text = const(reg, rel and via_a0)
        if a["abs_const"]:
            text = "abs(%s)" % text
    return text, sw, bool(a["neg"][i])


def sw_text(op, comps=None):
    text, sw, neg = op
    t = "%s.%s" % (text, "".join(COMP[c] for c in (comps or sw)))
    return "(-%s)" % t if neg else t
