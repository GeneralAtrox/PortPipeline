"""AVX lowering with explicit source snapshots and zero-extension on vector writes."""
from .lift import NONE, ea, rd, wr

NAMES = ("vzeroupper vmovd vmovdqu vmovntdq vpmovmskb vbroadcastss vinsertf128 vpextrd "
         "vpinsrd vpshufb vpcmpeqb vpcmpeqw vpxor vxorps vcvtqq2pd vcvttps2qq").split()


def lane(o, k):
    if o[0] == "m":
        return "rd32(%s + %du)" % (ea(o), 4*k)
    return "c->%s[%d][%d]" % ("ymm_hi" if k >= 4 else "xmm", o[1], k % 4)


def snapshot(name, o, n):
    return "u32 %s[%d] = {%s}; " % (name, n, ", ".join(lane(o, k) for k in range(n)))


def lift(ins):
    mn, ops = ins.mn, ins.ops
    if mn == "vzeroupper":
        return "memset(c->ymm_hi, 0, sizeof(c->ymm_hi));", NONE
    d, s = ops[:2]
    if mn == "vpmovmskb":
        n = s[2]//32
        code = snapshot("b", s, n) + "u32 mask = 0; "
        code += "for (u32 i = 0; i < %du; ++i) mask |= (u32)(((u8 *)b)[i] >> 7) << i; " % (4*n)
        return "{ " + code + wr(d, "mask") + " }", NONE
    if d[0] != "x":
        if mn in ("vmovd", "vpextrd"):
            return wr(d, lane(s, 0 if mn == "vmovd" else ops[2][1] & 3)), NONE
        code = "u32 p = %s; " % ea(d)
        if mn == "vmovntdq":
            code += "if (p & %du) { XB_SAVE(c); xb_trap(c, 0x%xu, 13u); return; } " % (s[2]//8-1, ins.addr)
        return "{ " + code + " ".join("wr32(p + %du, %s);" % (4*k, lane(s, k))
                                     for k in range(s[2]//32)) + " }", NONE
    n = d[2]//32
    if mn == "vmovd":
        code = "u32 v[4] = {%s, 0, 0, 0}; " % rd(s)
    elif mn == "vmovdqu":
        code = snapshot("v", s, n)
    elif mn == "vbroadcastss":
        code = "u32 b = %s, v[%d] = {%s}; " % (lane(s, 0), n, ", ".join(["b"]*n))
    elif mn == "vinsertf128":
        code = snapshot("v", s, n) + snapshot("b", ops[2], 4)
        code += "memcpy(v + %d, b, 16); " % (4*(ops[3][1] & 1))
    elif mn == "vpinsrd":
        code = snapshot("v", s, 4) + "v[%d] = %s; " % (ops[3][1] & 3, rd(ops[2]))
    elif mn in ("vcvtqq2pd", "vcvttps2qq"):
        code = snapshot("v", s, 4)
        code += "if (xb_%s(c, v)) { XB_SAVE(c); xb_trap(c, 0x%xu, 19u); return; } " % (mn, ins.addr)
    else:
        code = snapshot("a", s, n) + snapshot("b", ops[2], n) + "u32 v[%d]; " % n
        if mn == "vpshufb":
            code += ("for (u32 i = 0; i < %du; ++i) { u32 j = ((u8 *)b)[i]; "
                     "((u8 *)v)[i] = (j & 128u) ? 0 : ((u8 *)a)[(i & 16u) + (j & 15u)]; } " % (4*n))
        elif mn in ("vpcmpeqb", "vpcmpeqw"):
            bits = 8 if mn == "vpcmpeqb" else 16
            code += ("for (u32 i = 0; i < %du; ++i) { u32 x = a[i] ^ b[i]; v[i] = 0; "
                     "for (u32 j = 0; j < 32u; j += %du) if (!(x & (%du << j))) v[i] |= %du << j; } "
                     % (n, bits, (1 << bits)-1, (1 << bits)-1))
        else:
            code += "for (u32 i = 0; i < %du; ++i) v[i] = a[i] ^ b[i]; " % n
    code += "memcpy(c->xmm[%d], v, 16); " % d[1]
    code += ("memset(c->ymm_hi[%d], 0, 16);" if n == 4 else "memcpy(c->ymm_hi[%d], v+4, 16);") % d[1]
    return "{ " + code + " }", NONE
