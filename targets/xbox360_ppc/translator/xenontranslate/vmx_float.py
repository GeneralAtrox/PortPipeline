"""Vector float helper definitions."""
from .vmx_helpers import helper

# floats: words to and from f32, denormals flushed (non-Java mode)
helper("xv_wf", """
static f32 xv_wf(u32 w)
{
    union { f32 f; u32 w; } v;
    if ((w & 0x7f800000u) == 0) w &= 0x80000000u;
    v.w = w;
    return v.f;
}""")
helper("xv_fw", """
static u32 xv_fw(f32 f)
{
    union { f32 f; u32 w; } v;
    v.f = f;
    if ((v.w & 0x7f800000u) == 0) v.w &= 0x80000000u;
    return v.w;
}""")
helper("xv_isnan", """
static int xv_isnan(u32 w)
{
    return (w & 0x7f800000u) == 0x7f800000u && (w & 0x007fffffu) != 0;
}""")
# the NaN result of an operation on a, b (and c): the first NaN operand quieted, else r's NaN made the default one
helper("xv_nan3", """
static u32 xv_nan3(u32 r, u32 a, u32 b, u32 c, int n)
{
    if (xv_isnan(a)) return a | 0x00400000u;
    if (xv_isnan(b)) return b | 0x00400000u;
    if (n > 2 && xv_isnan(c)) return c | 0x00400000u;
    if (xv_isnan(r)) return 0x7fc00000u;
    return r;
}""", ["xv_isnan"])
helper("xv_f2b", """
static u64 xv_f2b(f64 x)
{
    union { f64 d; u64 b; } v;
    v.d = x;
    return v.b;
}""")
helper("xv_b2f", """
static f64 xv_b2f(u64 x)
{
    union { f64 d; u64 b; } v;
    v.b = x;
    return v.d;
}""")
# a double rounded once to single, when the double s is a + b with b's error lost: s is moved off an exact
# single-precision tie in the direction of the lost part, so the double-then-single rounding equals one rounding
helper("xv_rnd1", """
static f32 xv_rnd1(f64 s, f64 e)
{
    u64 b = xv_f2b(s);
    if (e != 0.0 && (b & 0x1fffffffull) == 0x10000000ull) {
        if ((e > 0.0) == (s > 0.0)) b++; else b--;
    }
    return (f32)xv_b2f(b);
}""", ["xv_f2b", "xv_b2f"])
# a * b + c in one rounding (a * b is exact in double; TwoSum gives the error of the double sum); the NaN operand
# priority is x, then the addend z, then y (the scalar PowerPC multiply-add rule, as TcVmx.fma3)
helper("xv_fma1", """
static u32 xv_fma1(u32 x, u32 y, u32 z, int neg)
{
    f64 p = (f64)xv_wf(x) * (f64)xv_wf(y);
    f64 c = (f64)xv_wf(z);
    f64 s = p + c;
    f64 bb = s - p;
    f64 e = (p - (s - bb)) + (c - bb);
    u32 r = xv_fw(xv_rnd1(s, e));
    if (xv_isnan(x)) return x | 0x00400000u;
    if (xv_isnan(z)) return z | 0x00400000u;
    if (xv_isnan(y)) return y | 0x00400000u;
    if (xv_isnan(r)) return 0x7fc00000u;
    if (neg) r ^= 0x80000000u;
    return r;
}""", ["xv_wf", "xv_fw", "xv_rnd1", "xv_isnan"])


def lanes_fp2(name, expr):
    helper(name, f"""
static xv {name}(xv a, xv b)
{{
    xv r;
    int k;
    for (k = 0; k < 4; k++) {{
        f32 x = xv_wf(a.w[k]), y = xv_wf(b.w[k]);
        r.w[k] = xv_nan3(xv_fw({expr}), a.w[k], b.w[k], 0, 2);
    }}
    return r;
}}""", ["xv_wf", "xv_fw", "xv_nan3"])


lanes_fp2("xv_vaddfp", "x + y")
lanes_fp2("xv_vsubfp", "x - y")
lanes_fp2("xv_vmulfp", "x * y")
helper("xv_vmaddfp", """
static xv xv_vmaddfp(xv a, xv b, xv c)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) r.w[k] = xv_fma1(a.w[k], b.w[k], c.w[k], 0);
    return r;
}""", ["xv_fma1"])
# vnmsubfp / vnmsubfp128: -(a * b - c) with one rounding, the negation after it (so an exact zero is -0); the NaN
# operand priority is a, then the addend c, then b (a NaN result keeps its sign, as TcVmx.fma3)
helper("xv_vnmsubfp", """
static xv xv_vnmsubfp(xv a, xv b, xv c)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) {
        u32 x = a.w[k], y = b.w[k], z = c.w[k];
        if (xv_isnan(x)) r.w[k] = x | 0x00400000u;
        else if (xv_isnan(z)) r.w[k] = z | 0x00400000u;
        else if (xv_isnan(y)) r.w[k] = y | 0x00400000u;
        else r.w[k] = xv_fma1(x, y, z ^ 0x80000000u, 1);
    }
    return r;
}""", ["xv_fma1", "xv_isnan"])
helper("xv_vmaxfp", """
static xv xv_vmaxfp(xv a, xv b)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) {
        u32 x = a.w[k], y = b.w[k];
        f32 fx = xv_wf(x), fy = xv_wf(y);
        if (xv_isnan(x) || xv_isnan(y)) r.w[k] = xv_nan3(0u, x, y, 0, 2);
        else if (fx > fy) r.w[k] = xv_fw(fx);
        else if (fy > fx) r.w[k] = xv_fw(fy);
        else r.w[k] = xv_fw(fx) & xv_fw(fy);
    }
    return r;
}""", ["xv_wf", "xv_fw", "xv_nan3", "xv_isnan"])
helper("xv_vminfp", """
static xv xv_vminfp(xv a, xv b)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) {
        u32 x = a.w[k], y = b.w[k];
        f32 fx = xv_wf(x), fy = xv_wf(y);
        if (xv_isnan(x) || xv_isnan(y)) r.w[k] = xv_nan3(0u, x, y, 0, 2);
        else if (fx < fy) r.w[k] = xv_fw(fx);
        else if (fy < fx) r.w[k] = xv_fw(fy);
        else r.w[k] = xv_fw(fx) | xv_fw(fy);
    }
    return r;
}""", ["xv_wf", "xv_fw", "xv_nan3", "xv_isnan"])
helper("xv_dot", """
static xv xv_dot(xv a, xv b, int n)
{
    xv r;
    int k;
    u32 w = xv_dot1(a.w, b.w, n);
    for (k = 0; k < 4; k++) r.w[k] = w;
    return r;
}""", ["xv_dot1"])
helper("xv_vmsum3fp", """
static xv xv_vmsum3fp(xv a, xv b)
{
    return xv_dot(a, b, 3);
}""", ["xv_dot"])
helper("xv_vmsum4fp", """
static xv xv_vmsum4fp(xv a, xv b)
{
    return xv_dot(a, b, 4);
}""", ["xv_dot"])
# estimates, computed to single precision (the hardware's tables are not modelled)
helper("xv_vrefp", """
static xv xv_vrefp(xv b)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) {
        f64 x = (f64)xv_wf(b.w[k]);
        f64 one = 1.0;
        r.w[k] = xv_isnan(b.w[k]) ? b.w[k] | 0x00400000u : xv_fw((f32)(one / x));
    }
    return r;
}""", ["xv_wf", "xv_fw", "xv_isnan"])
helper("xv_vrsqrtefp", """
static xv xv_vrsqrtefp(xv b)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) {
        f64 x = (f64)xv_wf(b.w[k]);
        f64 one = 1.0;
        if (xv_isnan(b.w[k])) r.w[k] = b.w[k] | 0x00400000u;
        else if (x < 0.0) r.w[k] = 0x7fc00000u;
        else r.w[k] = xv_fw((f32)(one / ppc_fsqrt(x)));
    }
    return r;
}""", ["xv_wf", "xv_fw", "xv_isnan"])
# 2^x: 2^floor(x) times 2^f for the fraction f in [0, 1) by its series (to well past single precision)
helper("xv_exp2", """
static f64 xv_exp2(f64 x)
{
    f64 n, f, t, s, p;
    int k, e;
    if (x != x) return x;
    if (x >= 128.0) return xv_b2f(0x7ff0000000000000ull);
    if (x <= -150.0) return 0.0;
    n = (f64)(s32)x;
    if (n > x) n -= 1.0;
    f = (x - n) * 0.6931471805599453;
    s = 1.0;
    t = 1.0;
    for (k = 1; k < 20; k++) {
        t = t * f / (f64)k;
        s += t;
    }
    e = (s32)n;
    p = 1.0;
    for (; e > 0; e--) p *= 2.0;
    for (; e < 0; e++) p *= 0.5;
    return s * p;
}""", ["xv_b2f"])
helper("xv_vexptefp", """
static xv xv_vexptefp(xv b)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++)
        r.w[k] = xv_isnan(b.w[k]) ? b.w[k] | 0x00400000u : xv_fw((f32)xv_exp2((f64)xv_wf(b.w[k])));
    return r;
}""", ["xv_wf", "xv_fw", "xv_isnan", "xv_exp2"])
# log2(x) = exponent + log2(mantissa), the mantissa's by 2 atanh((m - 1) / (m + 1)) / ln 2
helper("xv_log2", """
static u32 xv_log2(u32 w)
{
    f64 m, z, z2, t, s;
    int e, k;
    if (xv_isnan(w)) return w | 0x00400000u;
    if ((w & 0x7fffffffu) == 0 || (w & 0x7f800000u) == 0) return 0xff800000u;
    if (w & 0x80000000u) return 0x7fc00000u;
    if (w == 0x7f800000u) return w;
    e = (s32)((w >> 23) & 0xffu) - 127;
    m = (f64)xv_wf((w & 0x007fffffu) | 0x3f800000u);
    z = (m - 1.0) / (m + 1.0);
    z2 = z * z;
    t = z;
    s = 0.0;
    for (k = 1; k < 40; k += 2) {
        s += t / (f64)k;
        t *= z2;
    }
    return xv_fw((f32)((f64)e + 2.0 * s / 0.6931471805599453));
}""", ["xv_wf", "xv_fw", "xv_isnan"])
helper("xv_vlogefp", """
static xv xv_vlogefp(xv b)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) r.w[k] = xv_log2(b.w[k]);
    return r;
}""", ["xv_log2"])
# round to an integral value: mode 0 nearest even, 1 toward zero, 2 toward +inf, 3 toward -inf
helper("xv_rfi", """
static xv xv_rfi(xv b, int mode)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) {
        u32 w = b.w[k];
        f64 x = (f64)xv_wf(w), t;
        if (xv_isnan(w)) { r.w[k] = w | 0x00400000u; continue; }
        if ((w & 0x7f800000u) >= 0x4b000000u) { r.w[k] = xv_fw(xv_wf(w)); continue; }
        t = (f64)(s32)x;
        if (mode == 0) {
            f64 d = x - t;
            if (d > 0.5 || (d == 0.5 && ((s32)t & 1))) t += 1.0;
            else if (d < -0.5 || (d == -0.5 && ((s32)t & 1))) t -= 1.0;
        } else if (mode == 2) {
            if (t < x) t += 1.0;
        } else if (mode == 3) {
            if (t > x) t -= 1.0;
        }
        r.w[k] = xv_fw((f32)t) | (w & 0x80000000u);
    }
    return r;
}""", ["xv_wf", "xv_fw", "xv_isnan"])
for _n, _m in (("xv_vrfin", 0), ("xv_vrfiz", 1), ("xv_vrfip", 2), ("xv_vrfim", 3)):
    helper(_n, f"""
static xv {_n}(xv b)
{{
    return xv_rfi(b, {_m});
}}""", ["xv_rfi"])
helper("xv_pow2", """
static f64 xv_pow2(int n)
{
    f64 p = 1.0;
    for (; n > 0; n--) p *= 2.0;
    for (; n < 0; n++) p *= 0.5;
    return p;
}""")
# integer words to floats, scaled by 2^-uimm
helper("xv_vcfsx", """
static xv xv_vcfsx(xv b, int sh)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) r.w[k] = xv_fw((f32)((f64)(s32)b.w[k] * xv_pow2(-sh)));
    return r;
}""", ["xv_fw", "xv_pow2"])
helper("xv_vcfux", """
static xv xv_vcfux(xv b, int sh)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) r.w[k] = xv_fw((f32)((f64)b.w[k] * xv_pow2(-sh)));
    return r;
}""", ["xv_fw", "xv_pow2"])
# floats scaled by 2^uimm to integer words, toward zero, saturating (NaN gives 0)
helper("xv_vctsxs", """
static xv xv_vctsxs(xv b, int sh)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) {
        f64 x = (f64)xv_wf(b.w[k]) * xv_pow2(sh);
        if (xv_isnan(b.w[k])) r.w[k] = 0;
        else if (x >= 2147483647.0) r.w[k] = 0x7fffffffu;
        else if (x <= -2147483648.0) r.w[k] = 0x80000000u;
        else r.w[k] = (u32)(s32)x;
    }
    return r;
}""", ["xv_wf", "xv_isnan", "xv_pow2"])
helper("xv_vctuxs", """
static xv xv_vctuxs(xv b, int sh)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) {
        f64 x = (f64)xv_wf(b.w[k]) * xv_pow2(sh);
        if (xv_isnan(b.w[k]) || x <= 0.0) r.w[k] = 0;
        else if (x >= 4294967295.0) r.w[k] = 0xffffffffu;
        else r.w[k] = (u32)(u64)x;
    }
    return r;
}""", ["xv_wf", "xv_isnan", "xv_pow2"])


def fcmp(name, cond):
    helper(name, f"""
static xv {name}(xv a, xv b)
{{
    xv r;
    int k;
    for (k = 0; k < 4; k++) {{
        f32 x = xv_wf(a.w[k]), y = xv_wf(b.w[k]);
        r.w[k] = (!xv_isnan(a.w[k]) && !xv_isnan(b.w[k]) && {cond}) ? 0xffffffffu : 0u;
    }}
    return r;
}}""", ["xv_wf", "xv_isnan"])


fcmp("xv_vcmpeqfp", "x == y")
fcmp("xv_vcmpgefp", "x >= y")
fcmp("xv_vcmpgtfp", "x > y")
helper("xv_vcmpbfp", """
static xv xv_vcmpbfp(xv a, xv b)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) {
        f32 x = xv_wf(a.w[k]), y = xv_wf(b.w[k]);
        int nan = xv_isnan(a.w[k]) || xv_isnan(b.w[k]);
        r.w[k] = ((nan || !(x <= y)) ? 0x80000000u : 0u) | ((nan || !(x >= -y)) ? 0x40000000u : 0u);
    }
    return r;
}""", ["xv_wf", "xv_isnan"])
# CR6 of a dotted compare: every element all ones / every element zero
helper("xv_all1", """
static u32 xv_all1(xv a)
{
    return (a.w[0] & a.w[1] & a.w[2] & a.w[3]) == 0xffffffffu;
}""")
helper("xv_all0", """
static u32 xv_all0(xv a)
{
    return (a.w[0] | a.w[1] | a.w[2] | a.w[3]) == 0;
}""")
