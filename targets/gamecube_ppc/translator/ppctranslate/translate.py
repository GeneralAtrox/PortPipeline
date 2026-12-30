"""PowerPC 750CL (Gekko) machine code -> C, one function at a time, in PortPipeline's GameCube raw-C form (tc_rt.h).

Method: walk the function's reachable instructions from its entry inside its body, cut them into blocks at branch
targets, and lift every instruction into typed statements over C locals that stand for the registers (r0..r31 u32,
f0..f31 f64 for ps0 and p0..p31 for ps1, one u32 0/1 flag per CR bit, XER's CA/SO/OV, CTR, LR, ...). The passes
(passes.py) then propagate constants and copies, drop what nothing observes and fold single-use values into their
use; emit.py prints C and lays the flow out as loops and ifs (structure.py / cfgstruct.py, from sh2-translate).

The guest model is PortPipeline's judge model (targets/gamecube_ppc: target.json "abi", TcOracle):
- memory through rd8..rdf64 / wr8..wrf64 (big-endian guest MEM1); the stack is guest memory, r1 starts at the ABI's
  entry SP, LR at the return sentinel, r2/r13 and the GQRs at the project's fixed values; every other register is 0;
- a call (bl, bctrl, blrl, and a branch that leaves the body: a tail call) is tc_call / tc_callf with the callee's
  argument registers in TcArgs; afterwards r3 (or f1) is the result and r0, r4..r12, f0, f2..f13 and CTR are 0, as
  the oracle's mocked callee leaves them; CR, XER, r14..r31 and f14..f31 are kept;
- CodeWarrior's register save/restore helpers (_savegpr_NN, _restgpr_NN and family) run inline, as in the oracle;
  a function that is itself a helper entry is its chain to the blr, entered with r11, r14..r31 and f14..f31 from the
  vector (tc_inr, tc_inf: DP's TcVectors.frame), as the oracle enters it;
- a computed branch through a table of addresses inside the body (bctr after lwzx from a constant table) is a switch;
- single-precision results are (f64)(f32)(double operation); stfs stores with the 750CL's conversion (wrf32d);
  fctiw/fctiwz leave the 750CL's upper word; fmadds and family use DP's helpers (the oracle's two roundings).

Nothing here is specific to one game or address: everything comes from the machine code, the signature and the
target facts.
"""
from __future__ import annotations

import re
from dataclasses import dataclass, field

from . import expr as X
from .decode import Insn, disasm
from .expr import Call, Const, Var, ZERO, FZERO, u, s, load
from .ir import Assign, Block, CallS, Comment, Goto, If, Ret, Store, Switch
from .frames import HAS_LAST2, attach_exit_regs, exit_f1, exit_f2, generic_ret, reads_r12_on_entry, recursive_state
from .regs import CA, CR, CRB, F, OV, P, R, RA0, SO, U64, crname, vtype  # noqa: F401
from .flow import FlowAnalysis, gpr_writes, gpr_writes_any  # noqa: F401
from .instructions import InstructionOps, TranslateError, bitsf, fbits, mask32, rotmask, single  # noqa: F401
from .control import ControlOps
from .floating import FloatingOps


@dataclass
class Facts:
    entry_sp: int = 0x817FE000
    sentinel: int = 0x817FF000
    stack_lo: int = 0x817F0000
    ram: tuple = (0x80000000, 0x81800000)
    fixed: dict = field(default_factory=dict)       # "r2" -> value, "gqr0" -> value

    port_simd: bool = False

    @classmethod
    def from_target(cls, tj, fixed):
        a = tj.get("abi", {})
        m = tj.get("memory", {})
        st = m.get("stack", ["0x817f0000"])
        ram = m.get("ram", ["0x80000000", "0x81800000"])
        return cls(int(a.get("entry_sp", "0x817fe000"), 16), int(a.get("return_sentinel", "0x817ff000"), 16),
                   int(st[0], 16), (int(ram[0], 16), int(ram[1], 16)),
                   {k.lower(): int(v, 16) for k, v in (fixed or {}).items()})


@dataclass
class Signature:
    """The C signature and where each parameter lives (DP meta.json: params[].storage r3..r10 / f1..f8 / stack)."""
    name: str
    text: str
    params: list                    # [(name, kind, storage, stack_offset)]
    ret: str = "u32"                # void / u32 / s32 / u64 / f32 / f64
    callees: dict | None = None     # {callee address: [the registers DP compares at a call to it]}
    generic: bool = False
    returns: dict | None = None     # {callee address: 'r' / 'f' / 'v'}: where its result is (meta, then returns.py)

    @classmethod
    def from_meta(cls, meta):
        callees = None
        rets = {}
        if "callees" in meta:
            callees = {int(c["addr"], 16): list(c.get("regs", [])) for c in meta["callees"]}
            for c in meta["callees"]:
                r = (c.get("signature") or "").split(" ", 1)[0]
                if r:
                    rets[int(c["addr"], 16)] = "v" if r == "void" else "f" if r in ("f32", "f64") else "r"
        return cls(meta["name"], meta["signature"],
                   [(p["name"], p["kind"], p["storage"], p.get("stack_offset", -1)) for p in meta["params"]],
                   meta["ret"], callees, returns=rets)

    @classmethod
    def generic_for(cls, addr):
        """No meta: every argument register is a candidate parameter (the passes keep those the code reads)."""
        name = f"fn_{addr:08x}"
        params = [(f"arg_r{k}", "u32", f"r{k}", -1) for k in range(3, 11)]
        params += [(f"arg_f{k}", "f64", f"f{k}", -1) for k in range(1, 9)]
        return cls(name, "", params, "u32", None, True)


class FunctionTranslator(FlowAnalysis, InstructionOps, ControlOps, FloatingOps):
    def __init__(self, dol, entry, sig: Signature, facts: Facts, body, entries=None, comments=False):
        self.dol, self.entry, self.sig, self.facts = dol, entry, sig, facts
        self.body = sorted(body)              # [(lo, hi_exclusive)]
        self.entries = entries or set()
        self.comments = comments
        self.blocks: list[Block] = []
        self.ntemp = 0
        self.temps = {}                       # temp name -> type
        self.helpers = set()                  # px_ helpers the C needs
        self.notes = []                       # what the translation could not do exactly
        self.gqr_written = set()
        self.extra = []                       # synthetic blocks, laid out after the real ones
        self.nsyn = 0
        self.recursive = False
        self.indirect_self = set()
        self._flows = None                    # flows(): direct predecessors, built on first use

    # ------------------------------------------------------------------------------------------------- body
    def in_body(self, a):
        return any(lo <= a < hi for lo, hi in self.body)

    def insn(self, a):
        if not self.dol.has(a, 4):
            raise TranslateError(f"code outside the image at {a:08x}")
        return self.dol.insn(a)

    def is_helper(self, t):
        """CodeWarrior's register save/restore helpers (DP TcFlow.isSaveHelper's rule): only (r11)-based GPR/FPR/
        paired-single moves, mtlr r0 and mr r1,r11, ending in blr."""
        if self.in_body(t):
            return None
        return helper_walk(self.dol, t)

    # -------------------------------------------------------------------------------------------- helpers
    def temp(self, ty):
        n = f"t{self.ntemp}"
        self.ntemp += 1
        self.temps[n] = ty
        return n

    def label(self, a):
        return f"L_{a:08x}"

    def synth(self, stmts, term, hint):
        self.nsyn += 1
        b = Block(f"L_{hint}_{self.nsyn}")
        b.stmts, b.term = stmts, term
        self.extra.append(b)
        return b.label

    def ret_expr(self):
        r = self.sig.ret
        if r == "void":
            return None
        if r == "u32":
            return R(3)
        if r == "s32":
            return X.to_s32(R(3))
        if r == "f64":
            return F(1)
        if r == "f32":
            return X.cast("f32", F(1))
        if r == "u64":
            return X.binop("|", X.shl(X.cast(U64, R(3)), Const(32, U64)), X.cast(U64, R(4)), U64)
        raise TranslateError(f"return type {r}")

    def call(self, target, addr, tail=False):
        """The statements of a call: TcArgs, tc_call/tc_callf, then the mocked callee's clobbers."""
        auto = True
        args = []
        if isinstance(target, Const) and self.sig.callees is not None:
            regs = self.sig.callees.get(target.v & 0xFFFFFFFF)
            if regs is not None:
                auto = False
                for rg in regs:
                    if not re.fullmatch(r"r([3-9]|10)|f[1-8]|s[0-7]", rg):   # was dropped, or indexed past TcArgs
                        raise TranslateError(f"call at {addr:08x}: argument register {rg} is not one TcArgs holds")
                    k = int(rg[1:])
                    args.append(("r", k - 3, R(k)) if rg[0] == "r" else ("f", k - 1, F(k)) if rg[0] == "f" else
                                ("s", k, load("rd32", X.add(R(1), u(8 + 4 * k)))))
        if isinstance(target, Const) and reads_r12_on_entry(self.dol, target.v & 0xFFFFFFFF):
            args.append(("r12", 0, R(12)))  # TcArgs.r12: the callee reads it on entry (MWCC's __ptmf_scall)
        out = [CallS(target, args, addr, auto=auto)]
        out.append(Clobber("r0", ZERO))
        out.append(Clobber("r4", Call("tc_lastr4", [], "u32")))  # r3:r4, a 64-bit result's low word
        for k in range(5, 13):
            out.append(Clobber(f"r{k}", ZERO))
        out.append(Clobber("f0", FZERO))
        out.append(Clobber("f2", Call("tc_lastf2", [], "f64") if HAS_LAST2 else FZERO))  # a second float result
        for k in range(3, 14):
            out.append(Clobber(f"f{k}", FZERO))
        out.append(Clobber("ctr", ZERO))
        if not tail:
            out.append(Assign("lr", u(addr + 4)))
        return out

    def self_call(self, addr):
        """A linked branch to the entry uses the live guest state and runs the body again."""
        c = CallS(u(self.entry), [], addr)
        c.selfc = True
        return [Assign("lr", u(addr + 4)), c]

    def tail(self, target, addr):
        return self.call(target, addr, tail=True), Ret(self.ret_expr())


class Clobber(Assign):
    """A register a mocked callee leaves 0 (not a value of this function's own)."""
    __slots__ = ()


# ------------------------------------------------------------------------------------------------------- driver
ARG_REGS = [f"r{k}" for k in range(3, 11)] + [f"f{k}" for k in range(1, 9)]


def all_stmts(blocks):
    for b in blocks:
        yield from b.stmts
        if isinstance(b.term, Switch):
            yield from b.term.default


def fill_auto_args(ft, blocks):
    """A call DP's meta does not list passes every argument register the function set (own writes, parameters)."""
    defined = {stg for _, _, stg, _ in ft.sig.params}
    for s in all_stmts(blocks[1:]):
        if not isinstance(s, (Clobber, CallS)):
            defined |= s.writes()
    defined |= {"r3", "r4", "f1"} if any(isinstance(s, CallS) for s in all_stmts(blocks)) else set()  # call results, r3:r4 too
    regs = [r for r in ARG_REGS if r in defined]
    for s in all_stmts(blocks):
        if isinstance(s, CallS) and s.auto:
            s.args = [("r", int(r[1:]) - 3, R(int(r[1:]))) if r[0] == "r" else ("f", int(r[1:]) - 1, F(int(r[1:])))
                      for r in regs] + [x for x in s.args if x[0] == "r12"]


def var_types(ft, blocks):
    from .passes import children
    types = {n: k for n, k, _, _ in ft.sig.params}
    types.update(ft.temps)

    def walk(e):
        if isinstance(e, Var):
            types.setdefault(e.name, e.ty)
        for c in children(e):
            walk(c)
    for b in blocks:
        sts = list(b.stmts) + (list(b.term.default) if isinstance(b.term, Switch) else [])
        for s in sts:
            for w in s.writes():
                types.setdefault(w, ft.temps.get(w) or vtype(w))
            for e in s.exprs():
                walk(e)
        for e in b.term.exprs():
            walk(e)
    types["g_"] = "u32"
    return types


def helper_walk(dol, t):
    """The instructions of the save/restore helper chain entered at t up to its blr (FunctionTranslator.is_helper's
    rule), or None when t is not a helper entry."""
    if not dol.has(t, 4):
        return None
    out = []
    a = t
    for n in range(40):
        if not dol.has(a, 4):
            return None
        i = dol.insn(a)
        if i.op == "bclr" and (i.bo & 0x14) == 0x14 and not i.lk:
            return out if n > 0 else None
        if i.op in ("stw", "stfd", "lwz", "lfd", "psq_st", "psq_l") and i.ra == 11:
            out.append(i)
        elif i.op == "mtspr" and i.spr == 8 and i.rd == 0:
            out.append(i)
        elif i.op == "or" and i.ra == 1 and i.rs == 11 and i.rb == 11:
            out.append(i)
        else:
            return None
        a += 4
    return None


FRAME_REG = re.compile(r"([rf])(11|1[4-9]|2\d|3[01])")


def frame_entry(entry_vals):
    """A helper entry's registers at entry: r11 and r14..r31 from tc_inr, f14..f31 from tc_inf (DP's TcVectors.frame,
    vectors.txt X), in place of the 0 every other function starts them at (f11 is no frame register)."""
    for n in entry_vals:
        m = FRAME_REG.fullmatch(n)
        if m and n != "f11":
            k = int(m.group(2))
            entry_vals[n] = Call("tc_inr", [u(k)], "u32") if m.group(1) == "r" else Call("tc_inf", [u(k)], "f64")


def indirect_self_sites(ft, blocks):
    """Find where an indirect linked branch can call this body using the default callee memory effects."""
    from .passes import Fn, Propagator
    if not any(isinstance(s, CallS) and isinstance(s.target, Var) and ft.insn(s.addr).lk for s in all_stmts(blocks)):
        return set()
    probe = Propagator(Fn(blocks, var_types(ft, blocks), (ft.facts.stack_lo, ft.facts.ram[1])),
                       {}, track_stack=True, call_effects=False)
    probe.run(probe=True)
    return {a for a, target in probe.targets.items() if ft.insn(a).lk and target == ft.entry}


def translate_function(dol, entry, sig, facts, body, comments=False, structured=True, optimise=True, returns=None):
    """(C text, FunctionTranslator) for the function at entry whose body is [(lo, hi_exclusive)]. returns: the
    whole executable's return kinds (returns.analyse), for callees DP's meta does not describe. A helper entry
    (helper_walk) is its whole chain to the blr, whatever body Ghidra gave it (it splits the chains), with its frame."""
    from . import emit, passes
    walk = helper_walk(dol, entry)
    if walk is not None:
        body = [(entry, entry + 4 * len(walk) + 4)]
    if returns:
        sig.returns = {**returns, **(sig.returns or {})}
    ft = FunctionTranslator(dol, entry, sig, facts, body, comments=comments)
    blocks = ft.build()
    if sig.generic:
        r = {"r": "u32", "f": "f64", "v": "void"}.get((returns or {}).get(entry)) or generic_ret(blocks)
        if r != sig.ret:
            sig.ret = r
            ft = FunctionTranslator(dol, entry, sig, facts, body, comments=comments)
            blocks = ft.build()
    if sites := indirect_self_sites(ft, blocks):
        ft = FunctionTranslator(dol, entry, sig, facts, body, comments=comments)
        ft.indirect_self = sites
        blocks = ft.build()
    fill_auto_args(ft, blocks)
    types = var_types(ft, blocks)
    attach_exit_regs(blocks, types)
    if HAS_LAST2:
        exit_f2(blocks, types)
    if sig.generic:
        exit_f1(blocks, types, (returns or {}).get(entry), sig.ret)
    fn = passes.Fn(blocks, types, (facts.stack_lo, facts.ram[1]))
    if ft.recursive:
        recursive_state(ft, fn)
    params = {n for n, _, _, _ in sig.params}
    entry_vals = {n: passes.zero(t) for n, t in types.items()
                  if n not in params and n not in ft.temps and n not in ("g_", "sp_")}
    if walk is not None:
        frame_entry(entry_vals)
    if "r12" in entry_vals and reads_r12_on_entry(dol, entry):
        entry_vals["r12"] = Call("tc_inr", [u(12)], "u32")
    if ft.recursive:
        entry_vals = {n: v for n, v in entry_vals.items() if n not in ft.rec_regs}
    if optimise:
        passes.optimise(fn, entry_vals, ft.notes, returns=sig.returns)
    else:
        passes.remove_unreachable(fn)
        passes.choose_calls(fn, ft.notes, sig.returns)
    src = emit.function_text(ft, fn, structured)
    if len(src) > 58000:                # DP's work.c cap is 60 KB: the lean call form, then compact
        src = emit.function_text(ft, fn, structured, lean=True)
        if len(src) > 58000:
            src = emit.compact(src)
        if len(src) > 58000:
            src = emit.compact(emit.function_text(ft, fn, structured, dense=True))
    return src, ft
