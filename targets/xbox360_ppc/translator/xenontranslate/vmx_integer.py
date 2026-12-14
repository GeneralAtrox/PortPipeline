"""Vector integer helper definitions."""
from .vmx_helpers import helper

# integer lanes: (lane kind, count, get, set, signed cast, bits)
LANE = {"b": (16, "xv_gb", "xv_sb", "s8", 8), "h": (8, "xv_gh", "xv_sh", "s16", 16), "w": (4, None, None, "s32", 32)}


def lanes_int(name, kind, expr, signed=False, wide=False):
    """r[k] = expr over x = a[k], y = b[k] (signed: x, y as signed values; wide: in 64 bits)."""
    n, g, st, sc, nb = LANE[kind]
    ty = ("s64" if signed else "u64") if wide or kind == "w" else ("s32" if signed else "u32")
    if kind == "w":
        gx, gy = "a.w[k]", "b.w[k]"
    else:
        gx, gy = f"{g}(a, k)", f"{g}(b, k)"
    if signed:
        gx, gy = f"({ty})({sc}){gx}", f"({ty})({sc}){gy}"
    else:
        gx, gy = f"({ty}){gx}", f"({ty}){gy}"
    put = f"r.w[k] = (u32)({expr});" if kind == "w" else f"{st}(&r, k, (u32)({expr}));"
    helper(name, f"""
static xv {name}(xv a, xv b)
{{
    xv r = a;
    int k;
    for (k = 0; k < {n}; k++) {{
        {ty} x = {gx}, y = {gy};
        {put}
    }}
    return r;
}}""", [d for d in (g, st) if d])


def sat(lo, hi):
    return f"x {{op}} y < {lo} ? {lo} : x {{op}} y > {hi} ? {hi} : x {{op}} y"


for kind, bits in (("b", 8), ("h", 16), ("w", 32)):
    full = (1 << bits) - 1
    smax, smin = (1 << (bits - 1)) - 1, -(1 << (bits - 1))
    sfx = {"b": "ub", "h": "uh", "w": "uw"}[kind]
    ssx = {"b": "sb", "h": "sh", "w": "sw"}[kind]
    lanes_int(f"xv_vadd{sfx}m", kind, "x + y")
    lanes_int(f"xv_vsub{sfx}m", kind, "x - y")
    lanes_int(f"xv_vadd{sfx}s", kind, f"x + y > {full}u ? {full}u : x + y")
    lanes_int(f"xv_vsub{sfx}s", kind, "x < y ? 0u : x - y")
    lo_, hi_ = (f"({smin + 1}ll - 1)", f"{smax}ll") if bits == 32 else (smin, smax)
    lanes_int(f"xv_vadd{ssx}s", kind, sat(lo_, hi_).format(op="+"), signed=True)
    lanes_int(f"xv_vsub{ssx}s", kind, sat(lo_, hi_).format(op="-"), signed=True)
    lanes_int(f"xv_vmax{sfx}", kind, "x > y ? x : y")
    lanes_int(f"xv_vmin{sfx}", kind, "x < y ? x : y")
    lanes_int(f"xv_vmax{ssx}", kind, "x > y ? x : y", signed=True)
    lanes_int(f"xv_vmin{ssx}", kind, "x < y ? x : y", signed=True)
    lanes_int(f"xv_vavg{sfx}", kind, "(x + y + 1) >> 1", wide=True)
    lanes_int(f"xv_vavg{ssx}", kind, "(x + y + 1) >> 1", signed=True, wide=True)
    lanes_int(f"xv_vcmpequ{kind}", kind, f"x == y ? {full}u : 0u")
    lanes_int(f"xv_vcmpgtu{kind}", kind, f"x > y ? {full}u : 0u")
    lanes_int(f"xv_vcmpgts{kind}", kind, f"x > y ? {full}u : 0u", signed=True)
    m = bits - 1
    lanes_int(f"xv_vsl{kind}", kind, f"x << (y & {m})")
    lanes_int(f"xv_vsr{kind}", kind, f"x >> (y & {m})")
    lanes_int(f"xv_vsra{kind}", kind, f"x >> (y & {m})", signed=True)
    lanes_int(f"xv_vrl{kind}", kind, f"(y & {m}) ? (x << (y & {m})) | (x >> ({bits} - (y & {m}))) : x")
# a signed shift right is arithmetic (MSVC, as the C standard leaves it to the implementation)


def words(name, expr):
    helper(name, f"""
static xv {name}(xv a, xv b)
{{
    xv r;
    int k;
    for (k = 0; k < 4; k++) r.w[k] = {expr};
    return r;
}}""")


words("xv_vand", "a.w[k] & b.w[k]")
words("xv_vandc", "a.w[k] & ~b.w[k]")
words("xv_vor", "a.w[k] | b.w[k]")
words("xv_vxor", "a.w[k] ^ b.w[k]")
words("xv_vnor", "~(a.w[k] | b.w[k])")
helper("xv_vsel", """
static xv xv_vsel(xv a, xv b, xv c)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) r.w[k] = (a.w[k] & ~c.w[k]) | (b.w[k] & c.w[k]);
    return r;
}""")
helper("xv_bytes", """
static void xv_bytes(xv a, u32 *o)
{
    int k;
    for (k = 0; k < 16; k++) o[k] = xv_gb(a, k);
}""", ["xv_gb"])
helper("xv_vperm", """
static xv xv_vperm(xv a, xv b, xv c)
{
    xv r = a;
    u32 x[32];
    int k;
    xv_bytes(a, x);
    xv_bytes(b, x + 16);
    for (k = 0; k < 16; k++) xv_sb(&r, k, x[xv_gb(c, k) & 31u]);
    return r;
}""", ["xv_bytes", "xv_gb", "xv_sb"])
helper("xv_vsldoi", """
static xv xv_vsldoi(xv a, xv b, int sh)
{
    xv r = a;
    u32 x[32];
    int k;
    xv_bytes(a, x);
    xv_bytes(b, x + 16);
    for (k = 0; k < 16; k++) xv_sb(&r, k, x[k + sh]);
    return r;
}""", ["xv_bytes", "xv_sb"])
# whole-register shifts by octets (vB's byte 15, bits 1..4) and by bits (its bits 5..7)
helper("xv_vslo", """
static xv xv_vslo(xv a, xv b)
{
    xv r = a;
    u32 x[16];
    int k, sh = (int)((xv_gb(b, 15) >> 3) & 15u);
    xv_bytes(a, x);
    for (k = 0; k < 16; k++) xv_sb(&r, k, k + sh < 16 ? x[k + sh] : 0u);
    return r;
}""", ["xv_bytes", "xv_gb", "xv_sb"])
helper("xv_vsro", """
static xv xv_vsro(xv a, xv b)
{
    xv r = a;
    u32 x[16];
    int k, sh = (int)((xv_gb(b, 15) >> 3) & 15u);
    xv_bytes(a, x);
    for (k = 0; k < 16; k++) xv_sb(&r, k, k >= sh ? x[k - sh] : 0u);
    return r;
}""", ["xv_bytes", "xv_gb", "xv_sb"])
helper("xv_vsl", """
static xv xv_vsl(xv a, xv b)
{
    xv r;
    int k, sh = (int)(xv_gb(b, 15) & 7u);
    for (k = 0; k < 4; k++)
        r.w[k] = sh ? (a.w[k] << sh) | (k < 3 ? a.w[k + 1] >> (32 - sh) : 0u) : a.w[k];
    return r;
}""", ["xv_gb"])
helper("xv_vsr", """
static xv xv_vsr(xv a, xv b)
{
    xv r;
    int k, sh = (int)(xv_gb(b, 15) & 7u);
    for (k = 0; k < 4; k++)
        r.w[k] = sh ? (a.w[k] >> sh) | (k > 0 ? a.w[k - 1] << (32 - sh) : 0u) : a.w[k];
    return r;
}""", ["xv_gb"])


def merge(name, kind, high):
    n, g, st, _, _ = LANE[kind]
    half = n // 2
    off = "" if high else f" + {half}"
    if kind == "w":
        body = f"r.w[2 * k] = a.w[k{off}];\n        r.w[2 * k + 1] = b.w[k{off}];"
        deps = []
    else:
        body = f"{st}(&r, 2 * k, {g}(a, k{off}));\n        {st}(&r, 2 * k + 1, {g}(b, k{off}));"
        deps = [g, st]
    helper(name, f"""
static xv {name}(xv a, xv b)
{{
    xv r = a;
    int k;
    for (k = 0; k < {half}; k++) {{
        {body}
    }}
    return r;
}}""", deps)


for _k in "bhw":
    merge(f"xv_vmrgh{_k}", _k, True)
    merge(f"xv_vmrgl{_k}", _k, False)
helper("xv_vspltb", """
static xv xv_vspltb(xv b, int n)
{
    xv r = b;
    u32 v = xv_gb(b, n & 15);
    int k;
    for (k = 0; k < 16; k++) xv_sb(&r, k, v);
    return r;
}""", ["xv_gb", "xv_sb"])
helper("xv_vsplth", """
static xv xv_vsplth(xv b, int n)
{
    xv r = b;
    u32 v = xv_gh(b, n & 7);
    int k;
    for (k = 0; k < 8; k++) xv_sh(&r, k, v);
    return r;
}""", ["xv_gh", "xv_sh"])
helper("xv_vspltw", """
static xv xv_vspltw(xv b, int n)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) r.w[k] = b.w[n & 3];
    return r;
}""")
helper("xv_vspltis", """
static xv xv_vspltis(u32 w)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) r.w[k] = w;
    return r;
}""")


def pack(name, src, dst, expr, signed_src):
    """r = src lanes of a then b narrowed to dst lanes by expr over v (the source lane value)."""
    n, g, _, sc, _ = LANE[src]
    m, _, st, _, _ = LANE[dst]
    get = "x.w[j]" if src == "w" else f"{g}(x, j)"
    ty = "s64" if signed_src else "u64"
    val = f"({ty})({sc}){get}" if signed_src else f"({ty}){get}"
    put = f"{st}(&r, k, (u32)({expr}));"
    helper(name, f"""
static xv {name}(xv a, xv b)
{{
    xv r = a;
    int k;
    for (k = 0; k < {m}; k++) {{
        xv x = k < {n} ? a : b;
        int j = k < {n} ? k : k - {n};
        {ty} v = {val};
        {put}
    }}
    return r;
}}""", [d for d in (g, st) if d])


pack("xv_vpkuhum", "h", "b", "v", False)
pack("xv_vpkuwum", "w", "h", "v", False)
pack("xv_vpkuhus", "h", "b", "v > 255u ? 255u : v", False)
pack("xv_vpkuwus", "w", "h", "v > 65535u ? 65535u : v", False)
pack("xv_vpkshus", "h", "b", "v < 0 ? 0 : v > 255 ? 255 : v", True)
pack("xv_vpkswus", "w", "h", "v < 0 ? 0 : v > 65535 ? 65535 : v", True)
pack("xv_vpkshss", "h", "b", "v < -128 ? -128 : v > 127 ? 127 : v", True)
pack("xv_vpkswss", "w", "h", "v < -32768 ? -32768 : v > 32767 ? 32767 : v", True)


def unpack(name, src, dst, high):
    n, g, _, sc, _ = LANE[src]
    m, gd, st, _, _ = LANE[dst]
    off = "" if high else f" + {m}"
    get = f"{g}(b, k{off})"
    put = f"r.w[k] = (u32)(s32)({sc}){get};" if dst == "w" else f"{st}(&r, k, (u32)(s32)({sc}){get});"
    helper(name, f"""
static xv {name}(xv b)
{{
    xv r = b;
    int k;
    for (k = 0; k < {m}; k++) {put}
    return r;
}}""", [d for d in (g, st) if d])


unpack("xv_vupkhsb", "b", "h", True)
unpack("xv_vupklsb", "b", "h", False)
unpack("xv_vupkhsh", "h", "w", True)
unpack("xv_vupklsh", "h", "w", False)
helper("xv_vpermwi", """
static xv xv_vpermwi(xv b, int p)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) r.w[k] = b.w[(p >> (6 - 2 * k)) & 3];
    return r;
}""")
helper("xv_vrlimi", """
static xv xv_vrlimi(xv d, xv b, int m, int z)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) r.w[k] = (m & (8 >> k)) ? b.w[(k + z) & 3] : d.w[k];
    return r;
}""")
