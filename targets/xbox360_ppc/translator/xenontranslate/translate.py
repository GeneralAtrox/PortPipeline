"""Xenon (Xbox 360) PowerPC machine code -> C, one function at a time, in PortPipeline's Xbox 360 raw-C form
(targets/xbox360_ppc/runtime/tc_rt.h on DP's xbox360-ppc branch).

Method: walk the function's reachable instructions from its entry inside its body, cut them into blocks at branch
targets, and lift every instruction into typed statements over C locals that stand for the registers (r0..r31 u64,
f0..f31 f64, v0..v127 the 128-bit vector struct xv, one u32 0/1 flag per CR bit, XER's CA/SO/OV, CTR, LR, ...). The
passes (passes.py) then propagate constants and copies, drop what nothing observes and fold single-use values into
their use; emit.py prints C and lays the flow out as loops and ifs (structure.py / cfgstruct.py).

The guest model is PortPipeline's Xbox 360 judge model (target.json "abi", TcOracle, DESIGN.md):
- general registers are 64-bit and the title runs in 64-bit mode: 32-bit operations (the w forms, rlwinm, lwz, ...)
  take the low word and fill the upper word as the architecture says; CR0 of a dotted operation and the carry come
  from the 64-bit result; guest addresses are the low 32 bits of the effective address (rd8..rdf64, wr8..wrf64);
- r1 starts at the ABI's entry SP, LR at the return sentinel, r13 at the project's fixed value; every other register
  is 0;
- a call (bl, bctrl, a branch that leaves the body: a tail call) is tc_call / tc_callf with r3..r10, f1..f13 and the
  eight stack doublewords at r1+0x50 in TcArgs; afterwards r3 (or f1) is the result and r0, r4..r12, f0, f2..f13 and
  CTR are 0, as the oracle's mocked callee leaves them; CR, XER, the vector registers, r14..r31 and f14..f31 are kept;
  (the port form keeps the vector register file v0..v127 in the thread's tc_vr, fn_parts.vector_abi, and hands registers read before set on through tc_gr / tc_fr, fn_parts.hand_over)
- the compiler's register save/restore helpers (__savegprlr_N, __restgprlr_N and the FPR / VMX families: the
  catalog's helper_ranges) run inline, as in the oracle; a branch (not a call) to a helper returns afterwards;
- a computed branch through a table (bctr after a bounded index and a table load) is a switch; a table inside the body is never read (jtab.py);
- single-precision results are (f64)(f32)(double operation); lfs widens bit for bit (px_lfs) and stfs stores with the
  architecture's conversion (wrf32d, by bits), so a single copied through an FPR keeps its bits, a signalling NaN too;
  the multiply-adds use DP's helpers (the build's fma switch); the vector unit is vmx.py.

Nothing here is specific to one game or address: everything comes from the machine code, the signature and the
target facts.
"""
from __future__ import annotations

# Keep the public translator API available to the driver and its consumers.
from .lift_model import (
    re, dataclass, field, X, Insn, VECTOR_OPS, disasm,
    Call, Const, Var, ZERO, FZERO, u, s, q,
    load, Assign, Block, CallS, Comment, Goto, If, Ret,
    Store, Switch, jtab, TranslateError, Facts, INT_KINDS, Signature, CRB,
    U64, crname, vtype, R, F, CR, CA, SO,
    OV, RA0, lo32, s32, s64, zext, sext, mask32,
    M64, mask64, _rotmask, rotmask, rotmask64, fbits, bitsf, GPR_D,
    GPR_A, gpr_writes, CALL_CLOBBERS, Clobber, ARITH_XO, LOGIC, INT_LOADS, INT_STORES,
    FP_LOADS, FP_STORES, FP_A, FP_X, FENCES, NOPS,
)
from .lift_flow import ExploreFlow
from .lift_control import LiftControl
from .lift_integer import LiftInteger
from .lift_memory_fp import LiftMemoryFloat


class FunctionTranslator(ExploreFlow, LiftControl, LiftInteger, LiftMemoryFloat):
    def __init__(self, dol, entry, sig: Signature, facts: Facts, body, entries=None, comments=False):
        self.dol, self.entry, self.sig, self.facts = dol, entry, sig, facts
        self.body = sorted(body)              # [(lo, hi_exclusive)]
        self.entries = entries or set()
        self.comments = comments
        self.blocks: list[Block] = []
        self.ntemp = 0
        self.temps = {}                       # temp name -> type
        self.helpers = set()                  # px_ helpers the C needs
        self.vhelpers = set()                 # xv_ helpers (vmx.py)
        self.notes = []                       # what the translation could not do exactly
        self.extra = []                       # synthetic blocks, laid out after the real ones
        self.nsyn = 0


# ------------------------------------------------------------------------------------------------------- driver
ARG_REGS = [f"r{k}" for k in range(3, 11)] + [f"f{k}" for k in range(1, 14)]


def all_stmts(blocks):
    for b in blocks:
        yield from b.stmts
        if isinstance(b.term, Switch):
            yield from b.term.default


def translate_function(dol, entry, sig, facts, body, comments=False, structured=True, optimise=True, returns=None):
    """(C text, FunctionTranslator) for the function at entry whose body is [(lo, hi_exclusive)]. returns: the
    whole executable's return kinds (returns.analyse), for callees DP's meta does not describe."""
    from .fn_parts import fill_auto_args, generic_ret, hand_over, is_funclet, uncarried, unhanded, var_types, vector_abi  # noqa: E402  (in their own file: the cap)
    from . import emit, passes
    if returns:
        sig.returns = {**returns, **(sig.returns or {})}
    ft = FunctionTranslator(dol, entry, sig, facts, body, comments=comments)
    blocks = ft.build()
    if sig.generic:
        r = {"r": "u64", "f": "f64", "v": "void"}.get((returns or {}).get(entry)) or generic_ret(blocks)
        if r != sig.ret:
            sig.ret = r
            ft = FunctionTranslator(dol, entry, sig, facts, body, comments=comments)
            blocks = ft.build()
    fill_auto_args(ft, blocks)
    from .eh import land_of, records_ip, wire, LAND, SP
    eh_ip, land = records_ip(facts, entry), land_of(facts, entry)
    if facts.port:                      # the callee starts on the caller's stack pointer
        for s_ in all_stmts(blocks):
            if isinstance(s_, CallS):
                s_.args.append(("sp", 0, X.cast("u32", R(1))))
                s_.args.append(("r12", 0, X.cast("u32", R(12))))
                if isinstance(s_.target, Const) and is_funclet(ft.dol, s_.target.v & 0xFFFFFFFF):
                    for k in range(18):         # the funclet runs on the parent's registers
                        s_.args.append(("nv", k, R(14 + k)))
                if eh_ip:                       # eh.json: the runtime's frame walk reads each live frame's call site (runtime/xb_eh.h)
                    s_.args.append(("ip", 0, Const(s_.addr & 0xFFFFFFFF, "u32")))
                if isinstance(s_.target, Const):    # known before the passes: what a callee leaves alone keeps its value through them (keeps.py)
                    t_ = s_.target.v & 0xFFFFFFFF
                    jm = getattr(facts, "jumps", {}).get(t_)   # port/games/<game>/jumps.json: emit.py makes these a host setjmp / xb_longjmp
                    for k in range({"setjmp": 1, "longjmp": 2}.get(jm, 0)):
                        if not any(f == "r" and i == k for f, i, _ in s_.args):
                            s_.args.append(("r", k, R(3 + k)))
                    k_ = (sig.returns or {}).get(t_)
                    if k_ in ("r", "f", "v"):
                        s_.kind = k_
                        s_.keep_other = {"r": "f1", "f": "r3"}.get(k_) in (sig.keeps or {}).get(t_, ())
    params = {n for n, _, _, _ in sig.params} | ({"sp0", "tcr12", "tcr13"} | {f"tcnv{k}" for k in range(18)} if facts.port else set())
    if land:
        params |= {LAND, SP}
    if not facts.port and not getattr(facts, "exit_seed", False) and not getattr(facts, "exit_state", False):
        from .exit_form import vec_out; vec_out(blocks)  # noqa: E702  the judge compares the caller-visible vector registers
    ft.read_first = uncarried(blocks, params)   # before vector_abi: what a scan counts as carried
    if facts.port:   # the vector file through tc_vr, the rest a caller hands on through tc_gr / tc_fr
        ft.read_first += hand_over(blocks, ft.read_first, getattr(facts, "read_first_map", {}), params)
        vector_abi(blocks)
    ft.uncarried = uncarried(blocks, params) + unhanded(blocks, getattr(facts, "read_first_map", {})) if facts.port else ft.read_first   # a hand-over dropped shows
    if ft.uncarried and not facts.port and not getattr(facts, "exit_seed", False):   # the judge: what the vector seeds, read from it; the rest refused
        from .exit_form import seed_judge; ft.uncarried = seed_judge(ft, blocks, ft.uncarried)  # noqa: E702
    if ft.uncarried:
        ft.notes.append(f"reads {', '.join(ft.uncarried)} before setting them: taken as 0 (not handed over by the caller)")
    if land:                            # eh.py: the landing, after the scans (only the runtime reaches a continuation)
        try:
            wire(ft, blocks, land)
        except ValueError as e:
            raise TranslateError(str(e)) from None
    if getattr(facts, "exit_state", False):   # exit_form.py: the judge's record of the registers at each return
        from .exit_form import apply as exit_form; exit_form(ft, blocks, params)  # noqa: E702
    types = var_types(ft, blocks)
    fn = passes.Fn(blocks, types, (facts.stack_lo, facts.stack_hi))
    entry_vals = {n: passes.zero(t) for n, t in types.items()
                  if n not in params and n not in ft.temps and n != "g_" and t != "xv"}
    if optimise and not land:
        passes.optimise(fn, entry_vals, ft.notes, returns=sig.returns, port=bool(facts.port),
                        keep_stack=getattr(facts, "exit_state", False))
    else:
        # a landing function is not optimised: a continuation is reached from every call in a try block with the registers as
        # they stood there (volatile locals), which the passes' flow from the entry does not see; its stack stores too may be
        # read only by a catch funclet through r12
        passes.remove_unreachable(fn)
        from .other_result import choose_calls; choose_calls(fn, ft.notes, sig.returns, port=bool(facts.port))  # noqa: E702
    src = emit.function_text(ft, fn, structured)
    if len(src) > 58000:                # DP's work.c cap is 60 KB: the short calls, then no optional whitespace
        src = emit.compact(emit.function_text(ft, fn, structured, short=True))
    return src, ft
