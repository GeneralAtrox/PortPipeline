"""Keep register numbers until execution so C observes Status.FR changes."""
from .ir import assign, reg


def lower(i):
    t, s = i.t, i.d
    if i.s == 0:
        return assign(t, f"sx(fp_get(c,{s},32))")
    if i.s == 1:
        return assign(t, f"fp_get(c,{s},64)")
    if i.s == 2:
        return assign(t, "sx(c->fcsr)" if s == 31 else "0xa00")
    if i.s in (4,5):
        return f"fp_set(c,{s},{64 if i.s==5 else 32},{reg(t)});"
    if i.s == 6:
        return f"c->fcsr = (u32){reg(t)} & 0x183ffffu;" if s == 31 else ""
    return f"mips_fp(c,{i.s},{t},{s},{i.h},{i.word & 63});"
