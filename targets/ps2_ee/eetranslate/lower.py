"""One instruction to one C statement. What MIPS III has too goes to the N64 target's lowering."""
from targets.n64_mips.translator.mipstranslate import emit_judge as mips3
from targets.n64_mips.translator.mipstranslate.ir import assign, literal, reg

from . import lower_vu
from .decode import C0, MMI_SUB, PMFHL

REFUSED = {"syscall", "phmadh", "phmsbh", "bc0f", "bc0t", "bc0fl", "bc0tl", "bc2f", "bc2t", "bc2fl", "bc2tl", "mtc0",
           *C0.values()} - {"ei", "di"}
NOTHING = ("nop", "sync.l", "sync.p", "cache", "pref")
PARALLEL = {n for names in MMI_SUB.values() for n in names if n} | {"plzcw"}
SHIFTS = {"psllh": (0, 16), "psrlh": (2, 16), "psrah": (3, 16), "psllw": (0, 32), "psrlw": (2, 32), "psraw": (3, 32)}
COMPARE = {"c.eq.s": "==", "c.lt.s": "<", "c.le.s": "<="}
SINGLE = {"add.s": "ee_add(c,{a},{b})", "sub.s": "ee_sub(c,{a},{b})", "mul.s": "ee_mul(c,{a},{b})",
          "madd.s": "ee_mac(c,{a},{b},0)", "msub.s": "ee_mac(c,{a},{b},1)", "div.s": "ee_fdiv(c,{a},{b})",
          "sqrt.s": "ee_sqrt(c,{b})", "rsqrt.s": "ee_rsqrt(c,{a},{b})", "mov.s": "{a}",
          "abs.s": "ee_clear(c,{a} & 0x7fffffffu)", "neg.s": "ee_clear(c,{a} ^ 0x80000000u)",
          "max.s": "ee_clear(c,ps_pick({a},{b},1))", "min.s": "ee_clear(c,ps_pick({a},{b},0))",
          "cvt.w.s": "ps_to_int({a},0)", "cvt.s.w": "ps_from_int({a},0)"}


def check(ins):
    if ins.name in REFUSED:
        raise ValueError(f"unsupported instruction {ins.name}")


def lower(i, prev=None):
    n, op = i.name, i.word >> 26
    check(i)
    if n in NOTHING:
        return ""
    if n == "break":
        return "c->fault = 9; return;"
    if op == 16:
        return system(i)
    if op == 17:
        return single(i)
    if op == 18:
        return lower_vu.lower(i)
    if op == 28:
        return multimedia(i)
    a, b = reg(i.s), reg(i.t)
    where = f"(u32)({a} + {literal(i.imm)})"
    if n in ("lq", "sq"):
        return f"ee_set(c,{i.t},rdq(c,{where}));" if n == "lq" else f"wrq(c,{where},ee_get(c,{i.t}));"
    if n == "lqc2":
        return f"c->vf[{i.t}] = rdq(c,{where});" if i.t else f"(void)rdq(c,{where});"
    if n == "sqc2":
        return f"wrq(c,{where},c->vf[{i.t}]);"
    if n == "lwc1":
        return f"c->f[{i.t}] = (u32)rd(c,{where},4);"
    if n == "swc1":
        return f"wr(c,{where},4,c->f[{i.t}]);"
    if n in ("mult", "multu"):
        return f"ee_mult(c,0,{int(n == 'multu')},{i.d},{a},{b});"
    if n in ("movz", "movn"):
        return f"if ({b} {'==' if n == 'movz' else '!='} 0) {assign(i.d, a)}"
    if n == "mfsa":
        return assign(i.d, "c->sa")
    if n == "mtsa":
        return f"c->sa = (u32){a} & 15u;"
    if n == "mtsab":
        return f"c->sa = ((u32){a} ^ 0x{i.imm & 15:x}u) & 15u;"
    if n == "mtsah":
        return f"c->sa = ((u32){a} ^ 0x{i.imm & 7:x}u) << 1 & 14u;"
    return mips3.lower(i, prev)


def system(i):
    if i.name in ("ei", "di"):
        return f"tc_interrupts(c,{int(i.name == 'ei')});"
    if i.name == "mfc0" and i.d == 12 and not i.word & 0x7ff:
        return assign(i.t, "sx(c->status)")
    raise ValueError(f"unsupported instruction {i.name} (register {i.d})")


def single(i):
    n = i.name
    a, b = f"c->f[{i.d}]", f"c->f[{i.t}]"
    if n == "mfc1":
        return assign(i.t, f"sx({a})")
    if n == "mtc1":
        return f"{a} = (u32){reg(i.t)};"
    if n in ("cfc1", "ctc1"):
        if i.d != 31:
            raise ValueError(f"unsupported instruction {n} (control register {i.d})")
        if n == "cfc1":
            return assign(i.t, "sx(c->fcsr)")
        return f"c->fcsr = ((u32){reg(i.t)} & 0x83c078u) | 0x1000001u;"
    if n == "c.f.s":
        return "ee_condition(c,0);"
    if n in COMPARE:
        return f"ee_condition(c,ps_compare({a},{b}) {COMPARE[n]} 0);"
    accumulator = n in ("adda.s", "suba.s", "mula.s", "madda.s", "msuba.s")
    text = SINGLE[n.replace("a.s", ".s") if accumulator else n].format(a=a, b=b)
    return f"{'c->acc' if accumulator else f'c->f[{i.h}]'} = {text};"


def multimedia(i):
    n, a, b = i.name, reg(i.s), reg(i.t)
    if n in PARALLEL:
        return f"ee_{n}(c,{i.d},{i.s},{i.t});"
    if n in SHIFTS:
        kind, bits = SHIFTS[n]
        return f"ee_shift(c,{i.d},{i.t},{i.h},{kind},{bits});"
    if n.startswith("pmfhl."):
        return f"ee_pmfhl(c,{i.d},{PMFHL.index(n[6:])});"
    if n == "pmthl.lw":
        return f"ee_pmthl(c,{i.s});"
    if n in ("mfhi1", "mflo1"):
        return assign(i.d, f"c->{n[2:]}")
    if n in ("mthi1", "mtlo1"):
        return f"c->{n[2:]} = {a};"
    pipe, base = int(n.endswith("1")), n.rstrip("1")
    unsigned = int(base.endswith("u"))
    if base.startswith("div"):
        return f"ee_div(c,{pipe},{unsigned},{a},{b});"
    return f"ee_{base[:4]}(c,{pipe},{unsigned},{i.d},{a},{b});"
