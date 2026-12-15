"""SH-4 machine code -> C, one function at a time, in PortPipeline's raw-C form (tc_rt.h).

Method: decode the function's reachable instructions (recursive traversal from the entry; delay slots folded into
their branch), split them into blocks at branch targets, and emit one C statement (or a small braced group) per
instruction over local u32 registers r0..r15, the T/S/M/Q bits, MACH/MACL and PR, and local f32 registers
fr0..fr15 and a u32 FPUL. Blocks are laid out in address order, so fall-through stays fall-through; branches become
gotos to labels named after their addresses (the struct pass turns them into loops and ifs).

The guest model is DP's judge model (target.json "abi", "memory"; tc_rt.h):
- memory through rd8/16/32/rdf32 and wr8/16/32/wrf32 (little endian in the Dreamcast runtime); a load or store of a
  hardware register the project lists for the function goes through tc_hw_read32/tc_hw_write32/tc_hw_write16;
- the stack is guest memory: r15 starts at the ABI's entry r15 and push/pop are ordinary stores and loads;
- PR starts at the ABI's return sentinel, so `sts.l pr,@-r15` stores what the original stores;
- a call (bsr, bsrf, jsr, and a jump that leaves the body) is tc_call with r4..r7, fr4..fr11, the 8 stack words at
  r15 and r0..r3; runtime state (r8..r14, fr12..fr15, and fr0..fr15 when the whole FPU is state) is handed over at
  every call and at exit; only r0 and fr0 (the same result bits) change across a call (DP's mocked callee);
- the FPU modes FPSCR.SZ/PR/FR are followed through the code from the ABI's entry state (all 0): a paired move
  (SZ=1) is two single moves; frchg/fschg/fpchg also update the runtime's mode word (sh4_frchg, ...). A function its
  callers run with SZ=1 (project.json "fpscr_sz_from_caller") gets a body for each SZ, chosen by the runtime's mode
  at entry (sh4_sz); the SZ=0 one is the C a function without the fact gets. meta "fpscr_sz" (TcFpscr.Sz, from the
  callers' code) gives the modes it is called in (one body, or one per mode) and the callees that return with SZ
  changed: the modes follow their SZ at return, and the C sets it after the call (the judge's callee is mocked);
- PC-relative literal-pool loads and mova become constants, except a pool word the program writes at run time
  (project.json "written_code"): that load reads memory where the original does; computed jumps through a bounded
  table (braf/jmp after a cmp/hs or cmp/hi range check) become a switch over the table's targets.

Nothing here is specific to one game or address: everything comes from the machine code and the target facts.
"""
from __future__ import annotations

from .translate_model import (
    ARG_REGS, CTRL, DR_OPS, F, FMAC_TWO_ROUNDINGS, FPSCR_PR, FRS, Image, Insn, MASK_CMP, PR_OPS, R, SCRATCH,
    SELF_CMP, SPIN_GOTO, SQ_HELPERS, SQ_WRITE, STATE, SYSR, SYSTEM, Signature, TargetFacts, TranslateError,
    U32, _mask_cmp, arith_in, arith_made, bit_sources, call_widths, compact, dataclass, dataclasses, decode,
    def_table, disasm, extent_table, field, fill_call_args, fit, fold_p0, fpscr_sz, fpscr_pool_word, fpscr_restore,
    fpscr_spill, fpu_quiet_after, fpu_reads, fpu_writes, fr_after_call, h, in_const, jmpshape,
    loaded_table, math, nan_mixed, os, pair, re, reads, regkey, saved_only, sink_steps, sled_stop,
    sled_table, sq_callee_bytes, sq_callee_helpers, store_ea, table_unsigned, wide_const, width_table,
    writes
)
from .translate_discovery import Discovery
from .translate_jump_tables import JumpTables
from .translate_call_arguments import CallArguments
from .translate_fpu_state import FpuState
from .translate_calls import Calls
from .translate_integer_ops import IntegerOps
from .translate_float_ops import FloatOps
from .translate_branches import Branches
from .translate_control import ControlFlow
from .translate_rendering import Rendering


class FunctionTranslator(
    Discovery, JumpTables, CallArguments, FpuState, Calls,
    IntegerOps, FloatOps, Branches, ControlFlow, Rendering
):
    def __init__(self, image: Image, entry: int, sig: Signature, facts: TargetFacts, body=None, entries=None,
                 comments=True, ranges=None, spin=None, written=None, entry_sz=0):
        self.img, self.entry, self.sig, self.f = image, entry, sig, facts
        # the literal-pool bytes the program writes at run time (written_code): a load of one reads memory
        self.written = frozenset(written or ())
        self.entry_sz = entry_sz  # FPSCR.SZ at entry: 1 for the SZ=1 body of an fpscr_sz_from_caller function
        # the wait loops DP's project names (project.json "spin_waits": the ranges its evidence gives): a branch back
        # within one calls tc_spin() when it is taken, as the judge's reference halts there (TcSpin)
        self.spin = list(spin or ())
        self.body = body          # [(lo, hi)] inclusive, or None: discover
        # the function's ranges in the workspace's catalog ([(lo, hi)], hi exclusive: state/function_bodies.txt), for
        # the catalog's ranges of the function's body (state/function_bodies.txt) are its body too, where meta.json's
        # blocks miss some: PS2 8c17e520's last block (`rts` and its slot), Spawn 8c063f20's 8c063f30..8c063f4e
        # (but a range starting at a callee meta lists: the oracle calls it there, Dynamite Cop 8c02a800's 8c02a684)
        self.ranges = [(lo, hi) for lo, hi in ranges or () if lo == entry or lo not in (sig.callees or {})]
        self.entries = set(entries or ())
        self.comments = comments
        self.insns: dict[int, Insn] = {}     # every decoded instruction (primary and slots)
        self.primary: set[int] = set()       # addresses executed as an instruction of their own
        self.slots: set[int] = set()
        self.leaders: set[int] = {entry}
        self.switches: dict[int, list] = {}  # computed-jump address -> [targets]
        self.sleds: dict[int, int] = {}      # braf address -> slots: the census's unbounded sleds (jumptab.sled_table)
        self.used: set[str] = set()
        self.labels_used: set[int] = set()
        self.notes: list[str] = []
        self.callees: set[int] = set()       # constant call and tail-call targets
        # Coverage build (tools/coverage.py): `CV(k);` counters at every block and on both directions of every
        # conditional branch. Off for the judged C, which is then exactly what it is without this.
        self.instrument = False
        self.cov: list[dict] = []            # counter k -> {"kind": "block" | "taken" | "fallthrough", "addr"}
        self.mutation = None  # Mutation test (tools/coverage.py): (address, function(lines) -> lines) applied to one instruction's C.
        self.slot_handover = set()  # branches inside the body with a frchg in the slot (it hands over the banks)
        self.direct_rets = set()    # returns by `jmp @rN` with the entry PR in rN (no dispatch on PR)
        self._entry_pr = None       # holds_entry_pr: the registers that certainly hold the entry PR
        self._frame_in = None       # frame_regs: the registers that may hold a frame address, per instruction
        self._set_in = None         # set_args: the argument registers set since the entry or the last call
        self._ident_in = None       # float_idents: the identity constants each float register may hold
        self._arith_in = None       # float_arith: the float registers that certainly hold an arithmetic result
        self._fpscr_free = None     # fpscr_free: the sts/lds fpscr that only set FPSCR's untracked bits
        self.fpscr_why = None       # fpscr_free: why it refused, where the reason is known
        self.recursive = False      # the function calls itself: the body is the helper `body`, given r15 and PR
        self.sp_input = False       # the port form: every function's body is `body`, given r15 and PR (as recursive)
        self.call_helper = False    # calls to callees DP's meta does not list go through the tx_call helper (size)
        self.fill_args = True       # fill_call_args (off: fit's last resort for size)
        self.emitted: dict[int, list] = {}  # non-branch instruction -> its C lines (before any mutation)
        self.span: dict[int, list] = {}     # node -> [first, end) of its lines in the emitted items
        self.simplify = set()               # sh4translate.simplify.PASSES to apply
        self.dropped: set[int] = set()
        self.helpers: set[str] = set()      # static helpers the body uses (u2f, f2u, f_abs)
        self.handover: dict[int, set] = {}  # node -> the state it hands over and takes back when not all of it
        self.call_reads: dict[int, set] = {}    # node -> the registers its call's TcArgs block reads (call_args)


def translate_function(image, entry, sig, facts=None, body=None, entries=None, comments=True, simplify=None,
                       ranges=None, spin=None, sp_input=False, written=None, sz_from_caller=False, sleds=None):
    """simplify: the sh4translate.simplify passes to apply (None: all of them; () for none). ranges: the function's
    catalog ranges (FunctionTranslator.ranges). spin: its wait loops' ranges (FunctionTranslator.spin, spin_ranges).
    sp_input: the port form (FunctionTranslator.sp_input): the body takes r15 and PR as inputs, and the function
    itself passes the judge's entry values, so the judged text also runs in a port with a real stack. written: the
    pool bytes the program writes at run time (written_code). sz_from_caller: its callers run it with FPSCR.SZ 0 or 1
    (fpscr_sz_from_caller): a body for each, chosen at entry (by_mode). sleds: {braf: slots}, the census's branch
    sleds in this function (jumptab.sleds_of)."""

    from .simplify import PASSES
    if sp_input:
        # A real callee can leave an argument register for the next call even when the
        # harness only models its return value. Use the existing TcOut handoff in both
        # directions. Keep the caller's signature unchanged for non-port translations.
        sig = dataclasses.replace(sig, r_out=sig.r_out | frozenset(f"r{k}" for k in range(4, 8)))
    passes = set(PASSES if simplify is None else simplify)

    def make(cm, helper=False, sz=0, lean=False):
        try:
            return made(cm, helper, body, sz, lean)
        except TranslateError as e:
            # Ghidra's body can stop short of the machine code's own flow (a branch into a delay slot that then runs
            # on past it): the flow is followed from the entry instead, up to the other functions' entries
            if body is None or not str(e).startswith("flow reaches"):
                raise
            return made(cm, helper, None, sz, lean)

    def made(cm, helper, extent, sz, lean=False):
        ft = FunctionTranslator(image, entry, sig, facts or TargetFacts(), extent, entries, cm, ranges, spin,
                                written, sz)
        ft.simplify = passes
        ft.call_helper = helper
        ft.fill_args = not lean
        ft.sp_input, ft.sleds = sp_input, dict(sleds or ())
        return ft.translate()
    if sz_from_caller or tuple(sig.sz_entry) == (0, 1):
        return fit(lambda cm, helper=False, lean=False: by_mode(make(cm, helper, 0, lean), make(cm, helper, 1, lean),
                                                                sig.name), comments)
    if tuple(sig.sz_entry) == (1,):     # its callers all run it with SZ=1 (meta "fpscr_sz")
        return fit(lambda cm, helper=False, lean=False: make(cm, helper, 1, lean), comments)
    return fit(make, comments)


def by_mode(sz0, sz1, name):
    """One C from a function's two translations, FPSCR.SZ 0 and 1 at entry: the SZ=1 body as body_sz1, the SZ=0 one
    as body_sz0, and body (or, without one, the function itself) choosing between them by the runtime's FPSCR.SZ
    (sh4_sz). Both share the text before the body; the SZ=1 body's parameters are some of the SZ=0 one's."""
    def find(src):
        for nm in ("body", name):
            m = re.search(rf"^((?:static )?(\w+)) {nm}\(([^)]*)\)\n\{{\n.*?^\}}\n", src, re.M | re.S)
            if m:
                return nm, m
        raise TranslateError("FPSCR.SZ from the caller: no body to choose between")
    nm, a = find(sz0)
    nm1, b = find(sz1)
    if nm1 != nm or sz0[:a.start()] != sz1[:b.start()] or a.group(2) != b.group(2):
        raise TranslateError("FPSCR.SZ from the caller: the two translations differ outside the body")
    names = [p.split()[-1] for p in a.group(3).split(",") if p.strip() not in ("", "void")]
    names1 = [p.split()[-1] for p in b.group(3).split(",") if p.strip() not in ("", "void")]
    if not set(names1) <= set(names):
        raise TranslateError("FPSCR.SZ from the caller: the SZ=1 body takes what the SZ=0 one does not")

    def call(k, ps):    # body_szK in both forms: fn_ADDR_szK would break the judge's R5 (fn_ only for itself)
        return f"body_sz{k}({', '.join(ps)});"

    def rename(m, k):
        return m.group(0).replace(f"{m.group(1)} {nm}(", f"static {m.group(2)} body_sz{k}(", 1)
    one = f"return {call(1, names1)}" if a.group(2) != "void" else f"{{ {call(1, names1)} return; }}"
    zero = ("return " if a.group(2) != "void" else "") + call(0, names)
    choose = ("/* The FPSCR.SZ its caller runs it with picks the body (fmov moves 64-bit pairs while SZ is 1). */\n"
              f"{a.group(1)} {nm}({a.group(3)})\n{{\n    if (sh4_sz())\n        {one}\n    {zero}\n}}\n")
    return sz0[:a.start()] + rename(b, 1) + "\n" + rename(a, 0) + "\n" + choose + sz0[a.end():]


def written_code(project):
    """The code bytes the program writes at run time (project.json "written_code": {"ADDR" or "LO..HI": evidence},
    ADDR one 16-bit word, LO..HI the bytes from LO up to HI): a literal-pool load of one reads memory."""
    out = set()
    for k in (project.get("written_code") or {}):
        lo, _, hi = k.partition("..")
        lo = int(lo, 16)
        out.update(range(lo, int(hi, 16) if hi else lo + 2))
    return out


def sz_from_caller(project):
    """The functions their callers run with FPSCR.SZ set or clear (project.json "fpscr_sz_from_caller": {addr:
    evidence}; Toy Commander's TM2X handlers run inside 8c09de06's fschg pair)."""
    return {int(a, 16) for a in (project.get("fpscr_sz_from_caller") or {})}


def spin_ranges(project):
    """{entry: [(lo, hi)]} of the wait loops a DP project.json names ("spin_waits": {address: evidence}), the address
    ranges `8c0119d4..8c0119ee` its evidence gives."""
    out = {}
    for a, why in (project.get("spin_waits") or {}).items():
        out[int(a, 16)] = [(int(lo, 16), int(hi, 16)) for lo, hi in SPIN_RANGE.findall(why or "")]
    return out


SPIN_RANGE = re.compile(r"(?<![0-9a-fA-F])([0-9a-fA-F]{8})\.\.([0-9a-fA-F]{8})(?![0-9a-fA-F])")
