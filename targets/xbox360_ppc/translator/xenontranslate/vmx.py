"""The Xenon vector unit (AltiVec plus the VMX128 extension) -> C.

A vector register is the 128-bit struct `xv` (four big-endian words: w[0] holds bytes 0..3, the leftmost); every
vector instruction becomes a call of a static helper that work.c defines itself (PortPipeline's raw-C form allows
static helpers and a top-level typedef struct, and tc_rt.h has no vector interface yet). The helpers are written from
the AltiVec Technology Programming Environments Manual's operation descriptions and the VMX128 extension's
(REFERENCES.md); the operand order of every VMX128 form was checked against a reference disassembler's operand
display (tools/check_decoder.py).

Floating-point model (the judge's vector phase runs these helpers against TcVmx, the oracle's Java executor, on the
same inputs; the two are written apart from the same manual text, so a disagreement is a fault in one of them):
- non-Java mode as the Xbox 360 runs it: denormal inputs and results are flushed to zero of the same sign;
- a NaN operand gives that NaN quieted (operands in instruction order; a multiply-add takes vA, then the addend, then
  the multiplier), an invalid operation the default NaN 0x7fc00000;
- the multiply-adds round once (fused); the dot products (vmsum3fp128 / vmsum4fp128) sum exact products and round once
  to single (xv_dot1: exact limb arithmetic); the estimates (vrefp, vrsqrtefp, vexptefp, vlogefp) are computed to single
  precision, not with the hardware's tables, and the Direct3D pack/unpack formats (vmx_unpack.py) are the oracle's
  unverified ones, so a function using either is refused before it is judged (catalog "unsupported: vector estimate",
  TcFixups.refuseVector);
- saturating integer operations do not record VSCR[SAT].
"""
from __future__ import annotations

from . import expr as X
from .expr import Call, Const, Var, s, u
from .ir import Assign, Store
from .vmx_helpers import H, DEP, helper
from .vmx_float import fcmp, lanes_fp2
from .vmx_integer import LANE, lanes_int, merge, pack, sat, unpack, words
from . import vmx_memory  # register the vector loads and stores

XV = "xv"


class VmxUnsupported(Exception):
    pass


def V(n):
    return Var(f"v{n}", XV)


def vcall(fn, args):
    return Call(fn, args, XV)


# ------------------------------------------------------------------------------------------------ C helpers
TYPEDEF = "typedef struct { u32 w[4]; } xv;"

def helper_closure(names):
    need = set()
    work = [n for n in names if n in H]
    while work:
        n = work.pop()
        if n in need:
            continue
        need.add(n)
        work += DEP.get(n, [])
    return need


# The port form's fast path (runtime/xv_simd.h): a helper named here becomes, in the port form only, a call of its SSE
# version xs_<name> on these operands, with the scalar body kept beside it as xv_<name>_s. xb_vmx_mode picks the route:
# 0 SSE, 1 scalar (XB_VMX_SCALAR=1, or a host without SSSE3 / SSE4.1), 2 check (XB_VMX_CHECK=1: both, the scalar result
# used, a differing one counted by xb_vmx_check). The scalar body is the answer key; the judge's form is unchanged byte for byte.
SIMD = {}
_AB, _B = ("a", "b"), ("b",)
for _n in ("vperm",):
    SIMD[f"xv_{_n}"] = ("a", "b", "c")
for _n in ("vaddshs", "vsubuhm", "vslh", "vsrah", "vpkshus"):
    SIMD[f"xv_{_n}"] = _AB
for _n in ("vaddubm", "vsububm", "vaddubs", "vsububs", "vaddsbs", "vsubsbs", "vmaxub", "vminub", "vmaxsb", "vminsb",  # g2
           "vavgub", "vavgsb", "vcmpequb", "vcmpgtsb", "vcmpgtub", "vadduhm", "vadduhs", "vsubuhs", "vsubshs",  # g2
           "vmaxuh", "vminuh", "vmaxsh", "vminsh", "vavguh", "vavgsh", "vcmpequh", "vcmpgtsh", "vcmpgtuh", "vsrh",  # g2
           "vadduwm", "vsubuwm", "vmaxuw", "vminuw", "vmaxsw", "vminsw", "vcmpequw", "vcmpgtsw", "vcmpgtuw",  # g2
           "vslw", "vsrw", "vsraw"):  # g2
    SIMD[f"xv_{_n}"] = _AB  # g2
for _n in ("vpkshss", "vpkuhus", "vpkuhum", "vpkswss", "vpkswus", "vpkuwus", "vpkuwum", "vmrghb", "vmrglb",  # g3
           "vmrghh", "vmrglh"):  # g3
    SIMD[f"xv_{_n}"] = _AB  # g3
for _n in ("vupkhsb", "vupklsb", "vupkhsh", "vupklsh"):  # g3
    SIMD[f"xv_{_n}"] = _B  # g3
SIMD["xv_vsldoi"] = ("a", "b", "sh")  # g3
SIMD["xv_vspltb"] = ("b", "n")  # g3
SIMD["xv_vsplth"] = ("b", "n")  # g3
# g4: the float multiply-adds (FMA3) and dot products (SSE2 doubles). Their xs_ version may leave lanes to the scalar body
# (a NaN or infinite operand, a result at or below 2^-126, a dot product it cannot prove): it returns those lanes as a mask
# (bit k = word k) and the scalar body's words are used there (SIMD_MASK).
SIMD["xv_vmaddfp"] = ("a", "b", "c")  # g4
SIMD["xv_vnmsubfp"] = ("a", "b", "c")  # g4
SIMD["xv_vmsum3fp"] = _AB  # g4
SIMD["xv_vmsum4fp"] = _AB  # g4
SIMD_MASK = {"xv_vmaddfp", "xv_vnmsubfp", "xv_vmsum3fp", "xv_vmsum4fp"}
# g5: the word logic, merges and splat, and the single-operation floats. Written word by word and read back whole by an SSE
# helper, a vector also costs the host a failed store forward. The arithmetic leaves lanes with a NaN or infinite operand,
# the maximum and minimum those with a NaN. Still scalar: vrefp and vrsqrtefp, the conversions, vrlimi and vpermwi.
for _n in ("vand", "vandc", "vor", "vxor", "vnor", "vmrghw", "vmrglw", "vcmpeqfp", "vcmpgefp", "vcmpgtfp", "vcmpbfp",  # g5
           "vaddfp", "vsubfp", "vmulfp", "vmaxfp", "vminfp"):  # g5
    SIMD[f"xv_{_n}"] = _AB  # g5
SIMD["xv_vsel"] = ("a", "b", "c")  # g5
SIMD["xv_vspltw"] = ("b", "n")  # g5
SIMD_MASK |= {"xv_vaddfp", "xv_vsubfp", "xv_vmulfp", "xv_vmaxfp", "xv_vminfp"}  # g5
SIMD_INCLUDE = '#include "xv_simd.h"'


def simd_text(name, text):
    """The port form of helper `name`: the scalar body renamed xv_<name>_s, then xv_<name> choosing the route (SIMD_MASK:
    the lanes the fast version leaves are taken from the scalar body)."""
    ops = SIMD[name]
    xs = ", ".join(f"{x}.w" if x in ("a", "b", "c") else x for x in ops)
    sc = ", ".join(ops)
    head, body = text.split("\n{\n", 1)
    assert head.count(f"{name}(") == 1, name
    sid, short = sorted(SIMD).index(name), name[3:]
    if name in SIMD_MASK:
        return (f"{head.replace(name + '(', name + '_s(')}\n{{\n{body}\n{head}\n{{\n"
                f"    xv q_;\n"
                f"    int m_;\n"
                f"    if (xb_vmx_mode == 1) return {name}_s({sc});\n"
                f"    m_ = xs_{short}(q_.w, {xs});\n"
                f"    if (m_ || xb_vmx_mode == 2) {{\n"
                f"        xv s_ = {name}_s({sc});\n"
                f"        int k_;\n"
                f"        for (k_ = 0; k_ < 4; k_++)\n"
                f"            if (m_ & (1 << k_)) q_.w[k_] = s_.w[k_];\n"
                f"        if (xb_vmx_mode == 2) {{\n"
                f"            xb_vmx_check({sid}, \"{short}\", q_.w, s_.w);\n"
                f"            return s_;\n"
                f"        }}\n"
                f"    }}\n"
                f"    return q_;\n}}")
    return (f"{head.replace(name + '(', name + '_s(')}\n{{\n{body}\n{head}\n{{\n"
            f"    xv q_;\n"
            f"    if (xb_vmx_mode == 1) return {name}_s({sc});\n"
            f"    xs_{short}(q_.w, {xs});\n"
            f"    if (xb_vmx_mode == 2) {{\n"
            f"        xv s_ = {name}_s({sc});\n"
            f"        xb_vmx_check({sid}, \"{short}\", q_.w, s_.w);\n"
            f"        return s_;\n"
            f"    }}\n"
            f"    return q_;\n}}")


def helper_text(names, port=False):
    """The C of the vector helpers named (and what they use), each after its dependencies (port: with the SSE fast path
    of those in SIMD; the caller then includes SIMD_INCLUDE)."""
    need = helper_closure(names)
    out, done = [], set()

    def put(n):
        if n in done:
            return
        done.add(n)
        for d in DEP.get(n, []):
            put(d)
        out.append(simd_text(n, H[n]) if port and n in SIMD else H[n])
    for n in sorted(need):
        put(n)
    return out


from . import vmx_dot, vmx_unpack  # noqa: E402,F401  (register xv_dot1 and xv_vupkd3d)

# ------------------------------------------------------------------------------------------------- lifting
# AltiVec and VMX128 names -> (helper, operand list) where operands are fields of the instruction
SAME = {
    "vaddfp128": "vaddfp", "vsubfp128": "vsubfp", "vand128": "vand", "vandc128": "vandc", "vor128": "vor",
    "vxor128": "vxor", "vnor128": "vnor", "vmaxfp128": "vmaxfp", "vminfp128": "vminfp", "vmrghw128": "vmrghw",
    "vmrglw128": "vmrglw", "vslw128": "vslw", "vsrw128": "vsrw", "vsraw128": "vsraw", "vrlw128": "vrlw",
    "vslo128": "vslo", "vsro128": "vsro", "vpkshss128": "vpkshss", "vpkshus128": "vpkshus",
    "vpkswss128": "vpkswss", "vpkswus128": "vpkswus", "vpkuhum128": "vpkuhum", "vpkuhus128": "vpkuhus",
    "vpkuwum128": "vpkuwum", "vpkuwus128": "vpkuwus", "vupkhsb128": "vupkhsb", "vupklsb128": "vupklsb",
    "vupkhsh128": "vupkhsh", "vupklsh128": "vupklsh",
    "vrefp128": "vrefp", "vrsqrtefp128": "vrsqrtefp", "vexptefp128": "vexptefp", "vlogefp128": "vlogefp",
    "vrfim128": "vrfim", "vrfin128": "vrfin", "vrfip128": "vrfip", "vrfiz128": "vrfiz",
    "vcsxwfp128": "vcfsx", "vcuxwfp128": "vcfux", "vcfpsxws128": "vctsxs", "vcfpuxws128": "vctuxs",
    "vspltw128": "vspltw", "vcmpeqfp128": "vcmpeqfp", "vcmpgefp128": "vcmpgefp", "vcmpgtfp128": "vcmpgtfp",
    "vcmpbfp128": "vcmpbfp", "vcmpequw128": "vcmpequw", "vsldoi128": "vsldoi", "vperm128": "vperm",
    "vmulfp128": "vmulfp", "vmsum3fp128": "vmsum3fp", "vmsum4fp128": "vmsum4fp",
}
UNARY = {"vrefp", "vrsqrtefp", "vexptefp", "vlogefp", "vrfin", "vrfiz", "vrfip", "vrfim", "vupkhsb", "vupklsb",
         "vupkhsh", "vupklsh"}
UIMM = {"vspltb", "vsplth", "vspltw", "vcfsx", "vcfux", "vctsxs", "vctuxs"}
COMPARES = {"vcmpeqfp", "vcmpgefp", "vcmpgtfp", "vcmpbfp", "vcmpequb", "vcmpequh", "vcmpequw", "vcmpgtub",
            "vcmpgtuh", "vcmpgtuw", "vcmpgtsb", "vcmpgtsh", "vcmpgtsw"}
VLOADS = {"lvx": "xv_ld", "lvxl": "xv_ld", "lvx128": "xv_ld", "lvxl128": "xv_ld", "lvlx": "xv_ldl",
          "lvlxl": "xv_ldl", "lvlx128": "xv_ldl", "lvlxl128": "xv_ldl", "lvrx": "xv_ldr", "lvrxl": "xv_ldr",
          "lvrx128": "xv_ldr", "lvrxl128": "xv_ldr", "lvewx": "xv_ldew", "lvewx128": "xv_ldew", "lvehx": "xv_ldeh",
          "lvebx": "xv_ldeb"}
VSTORES = {"stvx": "xv_st", "stvxl": "xv_st", "stvx128": "xv_st", "stvxl128": "xv_st", "stvlx": "xv_stl",
           "stvlxl": "xv_stl", "stvlx128": "xv_stl", "stvlxl128": "xv_stl", "stvrx": "xv_str", "stvrxl": "xv_str",
           "stvrx128": "xv_str", "stvrxl128": "xv_str", "stvewx": "xv_stew", "stvewx128": "xv_stew",
           "stvehx": "xv_steh", "stvebx": "xv_steb"}
ALIGN = {"xv_ld": 15, "xv_st": 15, "xv_ldew": 3, "xv_stew": 3, "xv_ldeh": 1, "xv_steh": 1}


def lift(ft, i):
    from .translate import RA0, R, TranslateError, lo32
    o, f = i.op, i.f
    note = ft.notes.append
    if o in ("dst", "dstst", "dss"):
        return []
    if o in VLOADS or o in VSTORES or o in ("lvsl", "lvsr", "lvsl128", "lvsr128"):
        ea = lo32(X.add(RA0(i.ra), R(i.rb)))
        if o.startswith("lvs"):
            fn = "xv_lvsl" if "lvsl" in o else "xv_lvsr"
            ft.vhelpers.add(fn)
            return [Assign(f"v{i.vd}", vcall(fn, [ea]))]
        fn = VLOADS.get(o) or VSTORES[o]
        ft.vhelpers.add(fn)
        if fn in ALIGN:
            ea = X.band(ea, u(~ALIGN[fn] & 0xFFFFFFFF))
        if o in VLOADS:
            if fn in ("xv_ldew", "xv_ldeh", "xv_ldeb"):
                note(f"{o} at {i.addr:08x}: the other elements are 0 (undefined on hardware)")
            return [Assign(f"v{i.vd}", Call(fn, [ea], XV, load=True))]
        return [Store(fn, ea, V(i.vs))]
    if o == "mfvscr":
        ft.vhelpers.add("xv_vscr")
        note(f"mfvscr at {i.addr:08x}: VSCR is a variable (SAT is not recorded)")
        return [Assign(f"v{i.vd}", vcall("xv_vscr", [Var("vscr", "u32")]))]
    if o == "mtvscr":
        return [Assign("vscr", Call("xv_w3", [V(i.vb)], "u32"))]
    if o == "vupkd3d128":
        return vmx_unpack.lift(ft, i, o, V, vcall, s)
    if o == "vpkd3d128":
        return vmx_unpack.lift_pack(ft, i, o, V, vcall, s)
    base = SAME.get(o, o)
    fn = "xv_" + base
    d = f"v{i.vd}"
    if o == "vmaddfp128":                          # vD = vA * vB + vD
        args, fn = [V(i.va), V(i.vb), V(i.vd)], "xv_vmaddfp"
    elif o == "vmaddcfp128":                       # vD = vA * vD + vB
        args, fn = [V(i.va), V(i.vd), V(i.vb)], "xv_vmaddfp"
    elif o == "vnmsubfp128":                       # vD = -(vA * vB - vD)
        args, fn = [V(i.va), V(i.vb), V(i.vd)], "xv_vnmsubfp"
    elif o in ("vmaddfp", "vnmsubfp"):             # vD = vA * vC + vB, -(vA * vC - vB)
        args = [V(i.va), V(i.vc), V(i.vb)]
    elif o == "vsel":                              # vD = (vA & ~vC) | (vB & vC)
        args = [V(i.va), V(i.vb), V(i.vc)]
    elif o == "vsel128":                           # the selector is vD
        args, fn = [V(i.va), V(i.vb), V(i.vd)], "xv_vsel"
    elif o in ("vperm", "vperm128"):
        args, fn = [V(i.va), V(i.vb), V(i.vc)], "xv_vperm"
    elif o in ("vsldoi", "vsldoi128"):
        args, fn = [V(i.va), V(i.vb), s(i.sh)], "xv_vsldoi"
    elif o == "vpermwi128":
        args, fn = [V(i.vb), s(i.perm)], "xv_vpermwi"
    elif o == "vrlimi128":
        args, fn = [V(i.vd), V(i.vb), s(i.imm), s(i.z)], "xv_vrlimi"
    elif o in ("vspltisb", "vspltish", "vspltisw", "vspltisw128"):
        k = i.simm
        w = {"b": (k & 0xFF) * 0x01010101, "h": (k & 0xFFFF) * 0x00010001}.get(o[7], k & 0xFFFFFFFF)
        args, fn = [u(w)], "xv_vspltis"
    elif base in UIMM:
        args = [V(i.vb), s(i.uimm)]
    elif base in UNARY:
        args = [V(i.vb)]
    else:
        if "va" not in f or "vb" not in f:
            raise TranslateError(f"unsupported vector instruction {o} at {i.addr:08x}")
        args = [V(i.va), V(i.vb)]
    if fn not in H:
        raise TranslateError(f"unsupported vector instruction {o} at {i.addr:08x}")
    ft.vhelpers.add(fn)
    if fn in ("xv_vrefp", "xv_vrsqrtefp", "xv_vexptefp", "xv_vlogefp"):
        note(f"{o} at {i.addr:08x}: an estimate, computed to single precision (the hardware's table is not modelled)")
    if fn in ("xv_vmsum3fp", "xv_vmsum4fp"):
        note(f"{o} at {i.addr:08x}: dot product rounded once (the hardware's rounding is unproven)")
    out = [Assign(d, vcall(fn, args))]
    if f.get("rc") and base in COMPARES:
        ft.vhelpers |= {"xv_all1", "xv_all0"}
        if base == "vcmpbfp":
            out += [Assign("c6lt", X.ZERO), Assign("c6gt", X.ZERO),
                    Assign("c6eq", Call("xv_all0", [V(i.vd)], "u32")), Assign("c6so", X.ZERO)]
        else:
            out += [Assign("c6lt", Call("xv_all1", [V(i.vd)], "u32")), Assign("c6gt", X.ZERO),
                    Assign("c6eq", Call("xv_all0", [V(i.vd)], "u32")), Assign("c6so", X.ZERO)]
    return out


helper("xv_w3", """
static u32 xv_w3(xv a)
{
    return a.w[3];
}""")
