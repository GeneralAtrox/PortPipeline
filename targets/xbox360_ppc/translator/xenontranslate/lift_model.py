"""Xenon signatures, register expressions and instruction families."""
from __future__ import annotations

import re
from dataclasses import dataclass, field

from . import expr as X
from .decode import Insn, VECTOR_OPS, disasm
from .expr import Call, Const, Var, ZERO, FZERO, u, s, q, load
from .ir import Assign, Block, CallS, Comment, Goto, If, Ret, Store, Switch
from . import jtab


class TranslateError(Exception):
    pass


@dataclass
class Facts:
    entry_sp: int = 0x700FE000
    sentinel: int = 0x700FF000
    stack_lo: int = 0x70000000
    stack_hi: int = 0x70100000
    fixed: dict = field(default_factory=dict)       # "r13" -> value
    helpers: list = field(default_factory=list)     # [(family, lo, hi_exclusive)]: frame helpers
    stack_args: int = 0x50
    port: bool = False      # the port kit's form: r1 is the caller's real stack pointer (TcArgs.sp), not the judge's constant
    exit_state: bool = False    # the judge's exit-state form (exit_form.py): every written register recorded at each return
    exit_seed: bool = False     # with exit_state, tools/x360_vote.py only: every r/f/v register read is seeded (tcv_in_*)

    @classmethod
    def from_target(cls, tj, fixed, helper_ranges=()):
        a = tj.get("abi", {})
        m = tj.get("memory", {})
        st = m.get("stack", ["0x70000000", "0x70100000"])
        fx = {k.lower(): int(v, 16) for k, v in (a.get("fixed_values") or {}).items()}
        fx.update({k.lower(): int(v, 16) for k, v in (fixed or {}).items()})
        sa = a.get("stack_args", {}).get("offset", 0x50)
        return cls(int(a.get("entry_sp", "0x700fe000"), 16), int(a.get("return_sentinel", "0x700ff000"), 16),
                   int(st[0], 16), int(st[1], 16), fx, [(n, lo, hi) for n, lo, hi in helper_ranges], sa)


INT_KINDS = ("u32", "s32", "u64", "s64", "u16", "s16", "u8", "s8")


@dataclass
class Signature:
    """The C signature and where each parameter lives (DP meta.json: params[].storage r3..r10 / f1..f13 / stack)."""
    name: str
    text: str
    params: list                    # [(name, kind, storage, stack_offset)]
    ret: str = "u64"                # void / u32 / s32 / u64 / s64 / f32 / f64
    callees: dict | None = None     # {callee address: [the registers DP compares at a call to it]}
    generic: bool = False
    returns: dict | None = None     # {callee address: 'r' / 'f' / 'v'}: where its result is (meta, then returns.py)
    keeps: dict | None = None       # {callee address: {registers the mocked callee leaves alone}} (meta "keeps")

    @classmethod
    def from_meta(cls, meta):
        callees, rets, keeps = None, {}, {}
        if "callees" in meta:
            callees = {int(c["addr"], 16): list(c.get("regs", [])) for c in meta["callees"]}
            keeps = {int(c["addr"], 16): set(c["keeps"]) for c in meta["callees"] if c.get("keeps")}
            for c in meta["callees"]:
                r = (c.get("signature") or "").split(" ", 1)[0]
                if r:
                    rets[int(c["addr"], 16)] = "v" if r == "void" else "f" if r in ("f32", "f64") else "r"
        return cls(meta["name"], meta["signature"],
                   [(p["name"], p["kind"], p["storage"], p.get("stack_offset", -1)) for p in meta["params"]],
                   meta["ret"], callees, returns=rets, keeps=keeps)

    @classmethod
    def generic_for(cls, addr):
        """No meta: every argument register is a candidate parameter (the passes keep those the code reads)."""
        name = f"fn_{addr:08x}"
        params = [(f"arg_r{k}", "u64", f"r{k}", -1) for k in range(3, 11)]
        params += [(f"arg_f{k}", "f64", f"f{k}", -1) for k in range(1, 14)]
        return cls(name, "", params, "u64", None, True)


CRB = ("lt", "gt", "eq", "so")
U64 = "u64"


def crname(bit):
    return f"c{bit // 4}{CRB[bit % 4]}"


def vtype(name):
    if re.fullmatch(r"f\d+", name):
        return "f64"
    if re.fullmatch(r"v\d+", name):
        return "xv"
    if re.fullmatch(r"c\d(lt|gt|eq|so)", name) or name in ("ca", "so", "ov"):
        return "flag"
    if name in ("fpscr", "xbc", "vrsave"):
        return "u32"
    return "u64"


def R(n):
    return Var(f"r{n}", U64)


def F(n):
    return Var(f"f{n}", "f64")


def CR(bit):
    return Var(crname(bit), "flag")


def CA():
    return Var("ca", "flag")


def SO():
    return Var("so", "flag")


def OV():
    return Var("ov", "flag")


def RA0(n):
    return q(0) if n == 0 else R(n)


def lo32(e):
    return X.cast("u32", e)


def s32(e):
    return X.cast("s32", e)


def s64(e):
    return X.cast("s64", e)


def zext(e):
    """A 32-bit value as a register: the upper word 0."""
    return X.cast(U64, X.cast("u32", e) if X.INT_BITS.get(e.ty) != 32 or e.ty in X.SIGNED else e)


def sext(e):
    """A 32-bit value as a register, sign-extended."""
    return X.cast(U64, X.cast("s32", e))


def mask32(mb, me):
    a = 0xFFFFFFFF >> mb
    b = (0xFFFFFFFF << (31 - me)) & 0xFFFFFFFF
    return (a & b) if mb <= me else (a | b)


M64 = 0xFFFFFFFFFFFFFFFF


def mask64(mb, me):
    a = M64 >> mb
    b = (M64 << (63 - me)) & M64
    return (a & b) if mb <= me else (a | b)


def _rotmask(x, sh, m, n, c):
    """((x rotl sh) & m) in n bits, written with plain shifts where the mask allows (c: the constant maker)."""
    full = (1 << n) - 1
    sh %= n
    if sh == 0:
        return X.band(x, c(m))
    low = (1 << sh) - 1
    if m & low == 0:                            # only x << sh reaches the mask
        e = X.shl(x, sh)
        return e if (m | low) == full else X.band(e, c(m))
    if m & ~low & full == 0:                    # only x >> (n - sh) does
        e = X.shr(x, n - sh)
        return e if m == low else X.band(e, c(m))
    return X.band(X.bor(X.shl(x, sh), X.shr(x, n - sh)), c(m))


def rotmask(x, sh, m):
    return _rotmask(x, sh, m, 32, u)


def rotmask64(x, sh, m):
    return _rotmask(x, sh, m, 64, q)


def fbits(e):
    return Call("px_f2b", [e], U64)


def bitsf(e):
    return Call("px_b2f", [e], "f64")


GPR_D = {"lwz", "lwzu", "lbz", "lbzu", "lhz", "lhzu", "lha", "lhau", "lwzx", "lwzux", "lbzx", "lbzux", "lhzx",
         "lhzux", "lhax", "lhaux", "lwbrx", "lhbrx", "lwarx", "ld", "ldu", "ldx", "ldux", "lwa", "lwax", "lwaux",
         "ldarx", "addi", "addis", "addic", "addic.", "subfic", "mulli", "add", "addc", "adde", "addme", "addze",
         "divw", "divwu", "mullw", "neg", "subf", "subfc", "subfe", "subfme", "subfze", "mulhw", "mulhwu", "mulld",
         "mulhd", "mulhdu", "divd", "divdu", "mfspr", "mftb", "mfcr", "mfocrf", "mfmsr"}
GPR_A = {"ori", "oris", "xori", "xoris", "andi.", "andis.", "rlwimi", "rlwinm", "rlwnm", "slw", "cntlzw", "and",
         "andc", "nor", "eqv", "xor", "orc", "or", "nand", "srw", "sraw", "srawi", "extsh", "extsb", "extsw", "sld",
         "srd", "srad", "sradi", "cntlzd", "rldicl", "rldicr", "rldic", "rldimi", "rldcl", "rldcr"}


def gpr_writes(i: Insn):
    o = i.op
    out = set()
    if o in GPR_D:
        out.add(i.rd)
    if o in GPR_A:
        out.add(i.ra)
    if o.startswith(("l", "st")) and (o.endswith("u") or o.endswith("ux")) and o not in ("lmw", "stmw"):
        out.add(i.ra)
    if o == "lmw":
        out |= set(range(i.rd, 32))
    return out


CALL_CLOBBERS = ["r0", *(f"r{k}" for k in range(4, 13)), "f0", *(f"f{k}" for k in range(2, 14)), "ctr"]


class Clobber(Assign):
    """A register a mocked callee leaves 0 (not a value of this function's own)."""
    __slots__ = ()


ARITH_XO = {"add", "addc", "adde", "addme", "addze", "divw", "divwu", "mullw", "neg", "subf", "subfc", "subfe",
            "subfme", "subfze", "mulhw", "mulhwu", "mulld", "mulhd", "mulhdu", "divd", "divdu"}
LOGIC = {"ori", "oris", "xori", "xoris", "andi.", "andis.", "slw", "srw", "sraw", "srawi", "cntlzw", "extsb", "extsh",
         "and", "or", "xor", "nand", "nor", "eqv", "andc", "orc", "extsw", "sld", "srd", "srad", "sradi", "cntlzd"}
INT_LOADS = {"lwz", "lwzu", "lwzx", "lwzux", "lbz", "lbzu", "lbzx", "lbzux", "lhz", "lhzu", "lhzx", "lhzux", "lha",
             "lhau", "lhax", "lhaux", "lwbrx", "lhbrx", "lwarx", "ld", "ldu", "ldx", "ldux", "lwa", "lwax", "lwaux",
             "ldarx"}
INT_STORES = {"stw", "stwu", "stwx", "stwux", "stb", "stbu", "stbx", "stbux", "sth", "sthu", "sthx", "sthux",
              "stwbrx", "sthbrx", "stwcx.", "std", "stdu", "stdx", "stdux", "stdcx."}
FP_LOADS = {"lfs", "lfsu", "lfsx", "lfsux", "lfd", "lfdu", "lfdx", "lfdux"}
FP_STORES = {"stfs", "stfsu", "stfsx", "stfsux", "stfd", "stfdu", "stfdx", "stfdux", "stfiwx"}
FP_A = {"fadd", "fadds", "fsub", "fsubs", "fmul", "fmuls", "fdiv", "fdivs", "fmadd", "fmadds", "fmsub", "fmsubs",
        "fnmadd", "fnmadds", "fnmsub", "fnmsubs", "fres", "frsqrte", "fsel", "fsqrt", "fsqrts"}
FP_X = {"fcmpu", "fcmpo", "frsp", "fctiw", "fctiwz", "fctid", "fctidz", "fcfid", "fneg", "fmr", "fnabs", "fabs",
        "mffs", "mtfsf", "mtfsfi", "mtfsb0", "mtfsb1", "mcrfs"}
# Memory barriers (Power ISA Book II, 4.4.3 and 4.4.1): in the port form each is a statement no load or store is moved
# across. isync orders nothing in memory (it is context synchronisation) and stays a no-op, as do the cache hints.
FENCES = {"sync": "tc_sync", "lwsync": "tc_lwsync", "eieio": "tc_eieio"}
NOPS = {"sync", "lwsync", "isync", "eieio", "dcbf", "dcbi", "dcbst", "dcbt", "dcbtst", "icbi", "tlbsync"}
