"""Scalar vector helper registry and lane access."""
H = {}          # name -> C text
DEP = {}        # name -> [names]


def helper(name, text, deps=()):
    H[name] = text.strip("\n")
    DEP[name] = list(deps)


# lane access
helper("xv_gb", """
static u32 xv_gb(xv a, int k)
{
    return (a.w[k >> 2] >> (24 - 8 * (k & 3))) & 0xffu;
}""")
helper("xv_sb", """
static void xv_sb(xv *a, int k, u32 v)
{
    int s = 24 - 8 * (k & 3);
    a->w[k >> 2] = (a->w[k >> 2] & ~(0xffu << s)) | ((v & 0xffu) << s);
}""")
helper("xv_gh", """
static u32 xv_gh(xv a, int k)
{
    return (a.w[k >> 1] >> (16 - 16 * (k & 1))) & 0xffffu;
}""")
helper("xv_sh", """
static void xv_sh(xv *a, int k, u32 v)
{
    int s = 16 - 16 * (k & 1);
    a->w[k >> 1] = (a->w[k >> 1] & ~(0xffffu << s)) | ((v & 0xffffu) << s);
}""")
