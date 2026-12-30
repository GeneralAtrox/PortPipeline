"""Additional Win32 SIMD forms. Snapshot inputs before overwriting any lane."""
from .decode_sse import WIDEN
from .lift import NONE, ea, wr

FP = "haddpd hsubps hsubpd addsubps addsubpd dpps dppd roundps roundpd roundss roundsd".split()
NAMES = FP + list(WIDEN.values()) + (
    "pmaddubsw pblendvb blendvps blendvpd pblendw blendps blendpd pmuldq pcmpeqq pcmpgtq "
    "packusdw pminsb pminsd pminuw pminud pmaxsb pmaxuw pmaxud pextrb pextrd extractps insertps").split()
WIDTH = dict(b=8, w=16, d=32, q=64)


def lift(ins):
    mn, (d, s) = ins.mn, ins.ops[:2]
    imm = ins.ops[2][1] if len(ins.ops) == 3 else 0
    if mn in ("pextrb", "pextrd", "extractps"):
        n = 8 if mn == "pextrb" else 32
        i, shift = divmod((imm*n) % 128, 32)
        return wr(d, f"(u{n})(c->xmm[{s[1]}][{i}] >> {shift})"), NONE
    dst = f"c->xmm[{d[1]}]"
    code = ""
    trap = "XB_SAVE(c); xb_trap(c, 0x%xu, %%du); return;" % ins.addr
    if s[0] == "m":
        code = f"u32 p = {ea(s)}; "
        if s[5] == 128:
            code += "if (p & 15u) { " + trap % 13 + " } "
        vals = "rd16(p)" if s[5] == 16 else ", ".join(f"rd32(p+{i*4}u)" for i in range(s[5]//32))
        code += "u32 src[4] = {" + vals + "}; "
        src = "src"
    else:
        src = f"c->xmm[{s[1]}]"
    if mn in FP:
        code += f"if (xb_{mn}({dst}, {src}, {imm}u, c)) {{ " + trap % 19 + " }"
        return "{ " + code + " }", NONE
    if mn == "insertps":
        lane = 0 if s[0] == "m" else imm >> 6
        code += f"{dst}[{imm >> 4 & 3}] = {src}[{lane}]; "
        code += " ".join(f"{dst}[{i}] = 0;" for i in range(4) if imm & (1 << i))
        return "{ " + code + " }", NONE
    if mn.startswith("pmov"):
        n, w = map(WIDTH.get, mn[-2:])
        t = "s" if mn[4] == "s" else "u"
        code += f"{t}{n} b[{128//w}]; memcpy(b, {src}, sizeof(b)); "
        expr = f"(u{w})b[i]"
    else:
        if mn.startswith(("pmin", "pmax")):
            w = n = WIDTH[mn[-1]]
            typ = mn[-2]
            cmp = "<" if mn.startswith("pmin") else ">"
            expr = f"a[i] {cmp} b[i] ? (u{w})a[i] : (u{w})b[i]"
        elif mn in ("pcmpeqq", "pcmpgtq"):
            w = n = 64
            typ = "s"
            expr = "a[i] %s b[i] ? ~0ull : 0ull" % ("==" if mn == "pcmpeqq" else ">")
        elif mn == "pmuldq":
            n, w, typ = 32, 64, "s"
            expr = "(u64)((s64)a[2*i] * b[2*i])"
        elif mn == "pmaddubsw":
            n, w, typ = 8, 16, "u"
            expr = "a[i*2] * (s8)b[i*2] + a[i*2+1] * (s8)b[i*2+1]"
        elif mn == "packusdw":
            n, w, typ = 32, 16, "s"
            expr = "i < 4 ? a[i] : b[i-4]"
        else:
            w = n = {"pblendvb": 8, "pblendw": 16, "blendps": 32, "blendvps": 32,
                     "blendpd": 64, "blendvpd": 64}[mn]
            typ = "u"
            cond = f"({imm}u >> i) & 1u"
            if "v" in mn:
                code += f"u{n} m[{128//n}]; memcpy(m, c->xmm[0], 16); "
                cond = f"m[i] >> {n-1}"
            expr = f"({cond}) ? b[i] : a[i]"
        code += f"{typ}{n} a[{128//n}], b[{128//n}]; memcpy(a, {dst}, 16); memcpy(b, {src}, 16); "
    code += f"u{w} v[{128//w}]; for (u32 i = 0; i < {128//w}u; ++i) {{ "
    if mn in ("pmaddubsw", "packusdw"):
        lo, hi = (-32768, 32767) if mn == "pmaddubsw" else (0, 65535)
        code += f"s32 t = {expr}; "
        expr = f"(u16)(t < {lo} ? {lo} : t > {hi} ? {hi} : t)"
    return "{ " + code + f"v[i] = {expr}; }} memcpy({dst}, v, 16); }}", NONE
