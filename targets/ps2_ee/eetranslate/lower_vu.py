"""VU0 macro-mode (COP2) instructions to C."""
import re

from targets.n64_mips.translator.mipstranslate.ir import assign, reg

ARITHMETIC = re.compile(r"v(add|sub|madd|msub|mul|max|mini)(a?)([xyzwqi]?)$")
KIND = dict(add="VU_ADD", sub="VU_SUB", madd="VU_MADD", msub="VU_MSUB", mul="VU_MUL", max="VU_MAX", mini="VU_MIN")
CONTROL = (*range(16), 16, 17, 18, 20, 21, 22)
VI = {"viadd": "+", "visub": "-", "viand": "&", "vior": "|"}


def lower(i):
    n, w = i.name, i.word
    if n == "qmfc2":
        return f"ee_set(c,{i.t},c->vf[{i.d}]);" if i.t else ""
    if n == "qmtc2":
        return f"c->vf[{i.d}] = ee_get(c,{i.t});" if i.d else ""
    if n in ("cfc2", "ctc2"):
        if i.d not in CONTROL:
            raise ValueError(f"unsupported instruction {n} (control register {i.d})")
        return assign(i.t, f"vu_cfc(c,{i.d})") if n == "cfc2" else f"vu_ctc(c,{i.d},{reg(i.t)});"
    return macro(i, n, w >> 21 & 15, i.d, i.t, i.h)


def macro(i, n, mask, s, t, d):
    """s, t and d are the VU's own fields; an immediate or a lane number sits in one of them for some."""
    found = ARITHMETIC.match(n)
    if found:
        kind, to_acc, source = found.groups()
        source = " xyzwqi".index(source) if source else 0
        return f"vu_arith(c,{KIND[kind]},{32 if to_acc else d},{mask},{s},{t},{source});"
    if n in ("vnop", "vwaitq"):
        return ""
    if n in ("vopmsub", "vopmula"):
        return f"vu_outer(c,{d if n == 'vopmsub' else 32},{s},{t},{int(n == 'vopmsub')});"
    if n.startswith(("vitof", "vftoi")):
        return f"vu_{n[1:5]}(c,{t},{mask},{s},{n[5:]});"
    if n == "vabs":
        return f"vu_abs(c,{t},{mask},{s});"
    if n in ("vmove", "vmr32"):
        return f"vu_move(c,{t},{mask},{s},{int(n == 'vmr32')});"
    if n == "vclipw":
        return f"vu_clip(c,{s},{t});"
    first, second = f"c->vf[{s}].w[{mask & 3}]", f"c->vf[{t}].w[{mask >> 2}]"
    if n in ("vdiv", "vsqrt", "vrsqrt"):
        return f"vu_divide(c,VU_{n[1:].upper()},{first},{second});"
    if n in VI:
        return f"vu_set_vi(c,{d & 15},c->vi[{s & 15}] {VI[n]} c->vi[{t & 15}]);"
    if n == "viaddi":
        return f"vu_set_vi(c,{t & 15},c->vi[{s & 15}] + 0x{(d & 15) - (d & 16) & 0xffffffff:x}u);"
    if n == "vmtir":
        return f"vu_set_vi(c,{t & 15},{first});"
    if n == "vmfir":
        return f"vu_from_vi(c,{t},{mask},{s & 15});"
    raise ValueError(f"unsupported instruction {n}")
