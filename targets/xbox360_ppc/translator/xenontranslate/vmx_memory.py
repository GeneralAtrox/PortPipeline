"""Vector memory helper definitions."""
from .vmx_helpers import helper

# the port form's vector register file (fn_parts.vector_abi): v0..v127 in the thread's tc_vr (runtime/xb_call.c)
# the judge form's entry value of a vector register (exit_form.seed_judge; tc_exit.c, vectors.txt S)
helper("xv_inv", """
static xv xv_inv(u32 n)
{
    xv r;
    tcx_in_v(n, r.w);
    return r;
}
""")


helper("xv_ldv", """
extern __declspec(thread) u32 tc_vr[128][4];
static xv xv_ldv(u32 k)
{
    xv r;
    int i;
    for (i = 0; i < 4; i++) r.w[i] = tc_vr[k][i];
    return r;
}""")
helper("xv_stv", """
extern __declspec(thread) u32 tc_vr[128][4];
static void xv_stv(u32 k, xv v)
{
    int i;
    for (i = 0; i < 4; i++) tc_vr[k][i] = v.w[i];
}""")
# memory
helper("xv_ld", """
static xv xv_ld(u32 ea)
{
    xv r;
    int k;
    for (k = 0; k < 4; k++) r.w[k] = rd32(ea + 4u * (u32)k);
    return r;
}""")
helper("xv_st", """
static void xv_st(u32 ea, xv v)
{
    int k;
    for (k = 0; k < 4; k++) wr32(ea + 4u * (u32)k, v.w[k]);
}""")
# lvlx: the bytes from ea to the end of its quadword, left-justified, zeros after; lvrx: the bytes of the quadword
# before ea, right-justified, zeros before
helper("xv_ldl", """
static xv xv_ldl(u32 ea)
{
    xv r = {0};
    int k, n = 16 - (int)(ea & 15u);
    for (k = 0; k < n; k++) xv_sb(&r, k, rd8(ea + (u32)k));
    return r;
}""", ["xv_sb"])
helper("xv_ldr", """
static xv xv_ldr(u32 ea)
{
    xv r = {0};
    int k, n = (int)(ea & 15u);
    u32 b = ea & ~15u;
    for (k = 0; k < n; k++) xv_sb(&r, 16 - n + k, rd8(b + (u32)k));
    return r;
}""", ["xv_sb"])
helper("xv_stl", """
static void xv_stl(u32 ea, xv v)
{
    int k, n = 16 - (int)(ea & 15u);
    for (k = 0; k < n; k++) wr8(ea + (u32)k, (u8)xv_gb(v, k));
}""", ["xv_gb"])
helper("xv_str", """
static void xv_str(u32 ea, xv v)
{
    int k, n = (int)(ea & 15u);
    u32 b = ea & ~15u;
    for (k = 0; k < n; k++) wr8(b + (u32)k, (u8)xv_gb(v, 16 - n + k));
}""", ["xv_gb"])
# lvewx / lvehx / lvebx: the element at the address's position; the other elements are undefined on hardware and 0 here
helper("xv_ldew", """
static xv xv_ldew(u32 ea)
{
    xv r = {0};
    r.w[(ea >> 2) & 3u] = rd32(ea);
    return r;
}""")
helper("xv_ldeh", """
static xv xv_ldeh(u32 ea)
{
    xv r = {0};
    xv_sh(&r, (int)((ea >> 1) & 7u), rd16(ea));
    return r;
}""", ["xv_sh"])
helper("xv_ldeb", """
static xv xv_ldeb(u32 ea)
{
    xv r = {0};
    xv_sb(&r, (int)(ea & 15u), rd8(ea));
    return r;
}""", ["xv_sb"])
helper("xv_stew", """
static void xv_stew(u32 ea, xv v)
{
    wr32(ea, v.w[(ea >> 2) & 3u]);
}""")
helper("xv_steh", """
static void xv_steh(u32 ea, xv v)
{
    wr16(ea, (u16)xv_gh(v, (int)((ea >> 1) & 7u)));
}""", ["xv_gh"])
helper("xv_steb", """
static void xv_steb(u32 ea, xv v)
{
    wr8(ea, (u8)xv_gb(v, (int)(ea & 15u)));
}""", ["xv_gb"])
helper("xv_lvsl", """
static xv xv_lvsl(u32 ea)
{
    xv r;
    int k;
    u32 s = ea & 15u;
    for (k = 0; k < 4; k++)
        r.w[k] = ((s + 4u * (u32)k) << 24) | ((s + 4u * (u32)k + 1u) << 16) | ((s + 4u * (u32)k + 2u) << 8) | (s + 4u * (u32)k + 3u);
    return r;
}""")
helper("xv_lvsr", """
static xv xv_lvsr(u32 ea)
{
    xv r;
    int k;
    u32 s = 16u - (ea & 15u);
    for (k = 0; k < 4; k++)
        r.w[k] = ((s + 4u * (u32)k) << 24) | ((s + 4u * (u32)k + 1u) << 16) | ((s + 4u * (u32)k + 2u) << 8) | (s + 4u * (u32)k + 3u);
    return r;
}""")
helper("xv_vscr", """
static xv xv_vscr(u32 w)
{
    xv r = {0};
    r.w[3] = w;
    return r;
}""")
