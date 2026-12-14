"""Shared image, signature, instruction and address helpers for SH-4 translation."""
from __future__ import annotations

import dataclasses
import math
import os
import re
from dataclasses import dataclass, field

from .decode import CTRL, SYSR, SYSTEM, Insn, decode, disasm
from . import jmpshape
from .gconst import def_table, in_const, table_unsigned, wide_const
from .jumptab import call_widths, extent_table, loaded_table, sled_stop, sled_table, width_table
from .csize import compact, fill_call_args, fit, sink_steps  # noqa: F401  (compact: tools/tx_keep, dp_judge)
from .framestore import (fpscr_pool_word, fpscr_restore, fpscr_spill, fpu_quiet_after, fr_after_call, saved_only)
from .framestore import arith_made, bit_sources, nan_mixed
from .framestore import float_arith as arith_in
from .sqmodel import SQ_HELPERS, SQ_WRITE, sq_callee_bytes, sq_callee_helpers
from .reg_effects import F, FRS, R, fpu_reads, fpu_writes, pair, reads, writes


class TranslateError(Exception):
    pass


@dataclass
class TargetFacts:
    image_base: int = 0x8C010000
    entry_sp: int = 0x8CFFE000
    sentinel: int = 0x8CFFF000
    little: bool = True     # the SH-4 runs the Dreamcast little endian
    hw_reads: frozenset = frozenset()   # hardware registers every function may read (target.json "hw_reads")

    @classmethod
    def from_target_json(cls, tj):
        a = tj.get("abi", {})
        jm = tj.get("judge_memory", {})
        base = jm.get("image_base") or tj.get("load_address", "0x8c010000")
        return cls(int(base, 16), int(a.get("entry_sp", "0x8cffe000"), 16),
                   int(a.get("return_sentinel", "0x8cfff000"), 16), True, frozenset(int(k, 16) for k in tj.get("hw_reads", {})))


class Image:
    def __init__(self, data: bytes, base: int, little=True):
        self.data, self.base, self.little = data, base, little

    def has(self, a, n=1):
        return self.base <= a and a + n <= self.base + len(self.data)

    def u16(self, a):
        if not self.has(a, 2):
            raise TranslateError(f"read outside the image at {a:08x}")
        o = a - self.base
        b0, b1 = self.data[o], self.data[o + 1]
        return (b1 << 8) | b0 if self.little else (b0 << 8) | b1

    def u32(self, a):
        lo, hi = (self.u16(a), self.u16(a + 2)) if self.little else (self.u16(a + 2), self.u16(a))
        return (hi << 16) | lo

    def insn(self, a):
        return decode(self.u16(a), a)


@dataclass
class Signature:
    """The C signature and where each parameter lives (DP meta.json: params[].storage r0..r7 / stack)."""
    name: str
    text: str
    params: list            # [(name, kind, storage)]
    ret: str = "u32"        # void/u32/s32/u64
    ret_reg: str | None = None
    callees: dict | None = None     # {callee address: [the argument registers DP compares at a call to it]}
    fpu_state: bool = False         # the whole FPU is runtime state (meta "fpu_state": a function that switches modes)
    fr0_result: bool = False        # fr0 is compared at exit besides the result (DP's fr0_results.txt)
    hw_reads: frozenset = frozenset()   # hardware registers the project lists for this function (meta "hw_ops")
    hw_writes: frozenset = frozenset()
    sq_window: str | None = None    # the register that may point into the store-queue window (meta "sq_window")
    fpscr_state: bool = False       # FPSCR is runtime state, compared at exit and at calls (meta "fpscr_state", TcFpscr)
    sq_callee: dict | None = None   # {callee: {"r4": bytes}}: what a callee stores through r4..r7 (meta "sq_callee")
    r_out: frozenset = frozenset()  # r4..r7 handed over like r8..r14: a callee's output read after it (meta "r_out"),
                                    # or the function's own, read by its callers (meta "r_exports"; TcOut); r1..r3
                                    # too, a callee's not modelled (meta "r_out_left": the mocks keep them)
    sz_entry: tuple = (0,)          # the FPSCR.SZ its callers run it with (meta "fpscr_sz", TcFpscr.Sz)
    sz_exits: dict | None = None    # {callee: "XY"}: its SZ at return entered with 0 (X) and 1 (Y), "u" unknown
    t_state: bool = False           # T handed over like r8..r14: a callee's T read after it (meta "t_out"), or the
                                    # function's own, read by its callers (meta "t_export"; TcTflag)
    stack_offsets: dict | None = None   # {parameter name: byte offset of its stack slot at entry} (meta stack_offset)
    r_live: dict | None = None      # {callee: r8..r14 the oracle's mocked call changes} (meta "r_live", TcLive)

    @classmethod
    def from_meta(cls, meta):
        callees = None
        if "callees" in meta:
            callees = {int(c["addr"], 16): list(c.get("regs", [])) for c in meta["callees"]}
        hw = meta.get("hw_ops") or {}
        return cls(meta["name"], meta["signature"], [(p["name"], p["kind"], p["storage"]) for p in meta["params"]],
                   meta["ret"], meta.get("ret_reg"), callees, bool(meta.get("fpu_state")), bool(meta.get("fr0_result")),
                   frozenset(int(r, 16) for r in (hw.get("reads") or {})),
                   frozenset(int(r, 16) for r in (hw.get("writes") or ())), meta.get("sq_window"),
                   bool(meta.get("fpscr_state")), sq_callee_bytes(meta.get("sq_callee")),
                   frozenset(r for regs in (meta.get("r_out") or {}).values() for r in regs.split(","))
                   | frozenset(meta.get("r_exports") or ())
                   | frozenset(r for regs in (meta.get("r_out_left") or {}).values() for r in regs.split(",")
                               if r in ("r1", "r2", "r3")),
                   *fpscr_sz(meta.get("fpscr_sz")), t_state=bool(meta.get("t_out") or meta.get("t_export")),
                   stack_offsets={p["name"]: p.get("stack_offset", -1) for p in meta["params"] if p["storage"] == "stack"},
                   r_live={int(c, 16): frozenset(r for r in v if r in STATE) for c, v in (meta.get("r_live") or {}).items()})

    @classmethod
    def generic(cls, addr):
        name = f"fn_{addr:08x}"
        return cls(name, f"u32 {name}(u32 a0, u32 a1, u32 a2, u32 a3)",
                   [("a0", "u32", "r4"), ("a1", "u32", "r5"), ("a2", "u32", "r6"), ("a3", "u32", "r7")], "u32")


U32 = 0xFFFFFFFF
# A diagnosis aid for stale test vectors, never for judged output: fmac as a product and a sum, rounded twice (as
# vectors made before DP's judge modelled the fused fmac expect). tools/stale.py sets it.
FMAC_TWO_ROUNDINGS = os.environ.get("SH4_FMAC_TWO_ROUNDINGS") == "1"
STATE = frozenset(f"r{k}" for k in range(8, 15))
ARG_REGS = frozenset([f"r{k}" for k in range(4, 8)] + [f"fr{k}" for k in range(4, 12)])
SCRATCH = frozenset([f"r{k}" for k in range(4)] + [f"fr{k}" for k in range(12)])
# FPU instructions whose meaning FPSCR.PR changes (PR=1: double precision)
PR_OPS = {"fadd", "fsub", "fmul", "fdiv", "fcmp/eq", "fcmp/gt", "fneg", "fabs", "fsqrt", "float", "ftrc", "fmac",
          "fsrra", "fsca", "fipr", "ftrv", "fcnvsd", "fcnvds", "frchg", "fschg"}
# their double forms under PR=1 (fpu_modes renames them OP.dr; operands DRn = fr n : fr n+1, n even): the runtime's pair
# helpers (tc_rt.h sh4_dadd, ...). fneg and fabs change only the sign of fr n (the high word): single moves of bits.
# fcnvsd/fcnvds exist only with PR=1; fmac, fsrra, fsca, fipr, ftrv, frchg, fschg and fldi0/1 are undefined there.
DR_OPS = {"fadd": "sh4_dadd", "fsub": "sh4_dsub", "fmul": "sh4_dmul", "fdiv": "sh4_ddiv", "fsqrt": "sh4_dsqrt",
          "fcmp/eq": "sh4_dcmpeq", "fcmp/gt": "sh4_dcmpgt", "float": "sh4_dfloat", "ftrc": "sh4_dftrc",
          "fcnvsd": "sh4_fcnvsd", "fcnvds": "sh4_fcnvds"}
FPSCR_PR = 0x00080000
# an integer register compared with itself as a whole operand (never fr: fr == fr is a NaN test)
SELF_CMP = re.compile(r"(?:(?<=\()|(?<== )|(?<=& )|(?<=\| )|(?<=!))\b(r1[0-5]|r[0-9]) (==|!=) \1\b(?=\)|;| &&| \|\|| \?)")
# `(K & x) == C` with a bit of C outside K is constant in the game itself (clang's -Wtautological-bitwise-compare)
MASK_CMP = re.compile(r"\((?:(0x[0-9a-f]+)u & (\w+)|(\w+) & (0x[0-9a-f]+)u)\) (==|!=) (0x[0-9a-f]+)u\b")


def _mask_cmp(m):
    k, c = int(m.group(1) or m.group(4), 16), int(m.group(6), 16)
    if c & ~k:
        return "0u" if m.group(5) == "==" else "1u"
    return m.group(0)


def h(v):
    v &= U32
    return f"0x{v:08x}u" if v >= 0x10000 else f"0x{v:x}u"   # addresses in full (DP's readable step reads them so)


def regkey(r):
    """Sort key of a register variable: r0..r15, then fr0..fr15."""
    return (2, 0) if r == "t" else (r.startswith("f"), int(r.lstrip("fr")))     # t: T as state (TcTflag)


# ------------------------------------------------------------------------------------------------ the translator


def fold_p0(a):
    """A jump or call target in its 0x8c... form, as TcBase.fold: the P0 mirror 0x0c..., and with fold_p0.ce (project.json
    ce_user_window, set by targets/dreamcast_sh4/translate.py) a Windows CE program's window 0x00010000..0x00ffffff."""
    return a | 0x80000000 if 0x0c000000 <= a < 0x0d000000 else a | 0x8c000000 if getattr(fold_p0, 'ce', 0) and 0x10000 <= a < 0x1000000 else a


def store_ea(i: Insn):
    """(address expression, size) of the memory an instruction stores to, as its C reads after the instruction's own
    statements (a pre-decrement has happened), or None for an instruction that stores nothing."""
    o, n, m = i.op, R(i.n), R(i.m)
    if o == "tas.b":
        return n, 1
    if o == "movca.l":
        return n, 4
    if o in ("sts.l", "stc.l"):
        return n, 4
    if o.startswith("fmov.s@") and o.endswith("_st") or o.startswith("fmov.d@") and o.endswith("_st"):
        k = 4 if o.startswith("fmov.s") else 8
        return (f"r0 + {n}" if o.endswith("@r0_st") else n), k
    if o.startswith("mov.") and o.endswith("_st"):
        k = {"b": 1, "w": 2, "l": 4}[o[4]]
        mode = o[5:]
        if mode == "@disp_st":
            base = m if o[4] in "bw" else n
            return (f"{base} + {i.imm}u" if i.imm else base), k
        if mode == "@r0_st":
            return f"r0 + {n}", k
        if mode == "@gbr_st":
            return f"sh4_stc_gbr() + {i.imm}u", k
        return n, k
    if o in ("and.b@gbr", "or.b@gbr", "xor.b@gbr"):
        return "sh4_stc_gbr() + r0", 1
    return None


SPIN_GOTO = re.compile(r"^goto L_([0-9a-f]{8});$")


def fpscr_sz(arg):
    """meta "fpscr_sz" (TcFpscr.Sz, core/sz_entry.arg: "sz:MODES[:CALLEE.XY_...]") as (Signature.sz_entry, sz_exits)."""
    if not arg:
        return (0,), None
    parts = arg.split(":")
    exits = {int(c, 16): x for c, x in (e.split(".") for e in parts[2].split("_"))} if len(parts) > 2 else None
    return tuple(int(m) for m in parts[1]), exits
