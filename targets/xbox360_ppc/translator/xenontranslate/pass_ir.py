"""IR expressions, control-flow simplification and stack access analysis."""
from __future__ import annotations

import struct

from collections import defaultdict

from . import expr as X
from .expr import Bin, Call, Cast, Cond, Const, Un, Var
from .ir import Assign, CallS, Comment, Goto, If, Ret, Store, Switch

FLOAT_REG = "f64"


def zero(ty):
    if ty in X.FLOAT:
        return Const(0.0, ty)
    if ty in X.TRUTH:
        return Const(0, "u32") if ty == "flag" else Const(0, "bool")
    return Const(0, ty)


# ------------------------------------------------------------------------------------------- expression rebuild
def rebuild(e, fn):
    """e with fn applied to every Var (fn(var) -> expr or None to keep) and every load Call (fn(call) after its
    arguments are rebuilt), folding as it goes."""
    if isinstance(e, Var):
        r = fn(e)
        return e if r is None else r
    if isinstance(e, Const):
        return e
    if isinstance(e, Un):
        a = rebuild(e.a, fn)
        if a is e.a:
            return e
        if e.op == "~":
            return X.bnot(a)
        if e.op == "!":
            return X.lnot(a)
        if e.op == "-":
            return X.fneg(a) if e.ty in X.FLOAT else X.neg(a)
        return Un(e.op, a, e.ty)
    if isinstance(e, Cast):
        a = rebuild(e.a, fn)
        if a is e.a:
            return e
        if e.ty == "f64" and isinstance(a, Cast) and a.ty == "f32":
            return X.fround(a.a)
        return X.cast(e.ty, a)
    if isinstance(e, Bin):
        a, b = rebuild(e.a, fn), rebuild(e.b, fn)
        if a is e.a and b is e.b:
            return e
        if e.op in X.CMP:
            return X.compare(e.op, a, b)
        if e.op in ("&&", "||"):
            return X.logic(e.op, a, b)
        return X.binop(e.op, a, b, e.ty)
    if isinstance(e, Cond):
        c, a, b = rebuild(e.c, fn), rebuild(e.a, fn), rebuild(e.b, fn)
        if c is e.c and a is e.a and b is e.b:
            return e
        return X.cond(c, a, b)
    if isinstance(e, Call):
        args = [rebuild(a, fn) for a in e.args]
        c = e if all(x is y for x, y in zip(args, e.args)) else fold_call(Call(e.fn, args, e.ty, e.load))
        if isinstance(c, Call) and c.load:
            r = fn(c)
            return c if r is None else r
        return c
    raise TypeError(e)


def fold_call(c):
    """Exact identities of the helpers (no rounding or memory involved)."""
    a = c.args
    if c.fn == "px_f2b" and isinstance(a[0], Call) and a[0].fn == "px_b2f":
        return a[0].args[0]
    if c.fn == "px_b2f" and isinstance(a[0], Call) and a[0].fn == "px_f2b":
        return a[0].args[0]
    if c.fn == "px_fdiv" and isinstance(a[1], Const) and a[1].v == 0.0:
        # x / +-0 by its bits (px_fdz): MSVC /W4 rejects a division by a constant zero (C4723)
        neg = struct.pack(">d", a[1].v)[0] >> 7
        return Call("px_fdz", [a[0], Const(neg << 63, "u64")], "f64")
    if c.fn == "ppc_cntlzw" and isinstance(a[0], Const):
        v = a[0].v & 0xFFFFFFFF
        return Const(32 - v.bit_length(), "u64")
    if c.fn == "ppc_cntlzd" and isinstance(a[0], Const):
        return Const(64 - (a[0].v & 0xFFFFFFFFFFFFFFFF).bit_length(), "u64")
    return c


def subst_vars(e, m):
    return rebuild(e, lambda v: m.get(v.name) if isinstance(v, Var) else None)


# ------------------------------------------------------------------------------------------------------- graph
class Fn:
    def __init__(self, blocks, types, stack, protect=()):
        self.blocks = blocks
        self.types = types              # var name -> type
        self.stack = stack              # (lo, hi): the stack window's addresses
        self.protect = set(protect)     # vars never removed (none by default)

    def index(self):
        self.by = {b.label: b for b in self.blocks}
        self.preds = defaultdict(list)
        for b in self.blocks:
            for s in b.term.succs():
                self.preds[s].append(b.label)

    def ty(self, name):
        return self.types.get(name, "u32")


def stmt_exprs(st):
    return st.exprs()


def all_exprs(fn):
    for b in fn.blocks:
        for st in b.stmts:
            yield from st.exprs()
        yield from b.term.exprs()
        if isinstance(b.term, Switch):
            for st in b.term.default:
                yield from st.exprs()


def remove_unreachable(fn):
    fn.index()
    seen, work = set(), [fn.blocks[0].label]
    while work:
        lab = work.pop()
        if lab in seen:
            continue
        seen.add(lab)
        work += fn.by[lab].term.succs()
    n = len(fn.blocks)
    fn.blocks = [b for b in fn.blocks if b.label in seen]
    fn.index()
    return len(fn.blocks) != n


def fold_branches(fn):
    changed = False
    for b in fn.blocks:
        t = b.term
        if isinstance(t, If):
            if isinstance(t.cond, Const):
                b.term = Goto(t.yes if t.cond.v else t.no)
                changed = True
            elif t.yes == t.no:
                b.term = Goto(t.yes)
                changed = True
        elif isinstance(t, Switch) and isinstance(t.e, Const):
            hit = [lab for v, lab in t.cases if v == t.e.v]
            if hit:
                b.term = Goto(hit[0])
                changed = True
    return changed


def merge_blocks(fn):
    """A block that only goes to a block nothing else reaches takes that block's code."""
    fn.index()
    changed = False
    entry = fn.blocks[0].label
    gone = set()
    for b in fn.blocks:
        if b.label in gone:
            continue
        while isinstance(b.term, Goto):
            c = fn.by[b.term.label]
            if c is b or c.label == entry or c.label in gone or len(fn.preds[c.label]) != 1:
                break
            b.stmts += c.stmts
            b.term = c.term
            gone.add(c.label)
            for s in c.term.succs():
                fn.preds[s] = [b.label if x == c.label else x for x in fn.preds[s]]
            changed = True
    if gone:
        fn.blocks = [b for b in fn.blocks if b.label not in gone]
        fn.index()
    return changed


# ---------------------------------------------------------------------------------------------- stack escapes
def in_stack(fn, v):
    return fn.stack[0] <= (v & 0xFFFFFFFF) < fn.stack[1]


def stack_escapes(fn):
    """True when a stack address is used other than as the whole address of a load or store (passed to a callee,
    stored, compared, indexed), or r1 is not a constant everywhere (a frame of run-time size): then any memory
    access may reach the frame, and stack stores all stay."""
    if any("r1" in e.vars() for e in all_exprs(fn)):
        return True
    def bad(e, as_addr=False):
        if isinstance(e, Const):
            return (not as_addr) and e.ty in ("u32", "u64") and in_stack(fn, e.v)
        if isinstance(e, Var):
            return False
        if isinstance(e, Call):
            if e.load:
                return bad(e.args[0], True)
            return any(bad(a) for a in e.args)
        if isinstance(e, (Un, Cast)):
            return bad(e.a)
        if isinstance(e, Bin):
            return bad(e.a) or bad(e.b)
        if isinstance(e, Cond):
            return bad(e.c) or bad(e.a) or bad(e.b)
        return False

    framed = []         # a stack address stored in the frame itself (the back chain stwu writes)

    def stmts(sts):
        for st in sts:
            if isinstance(st, Store):
                if bad(st.addr, True):
                    return True
                if bad(st.val):
                    a = const_addr(st.addr)
                    if a is None or not in_stack(fn, a) or not isinstance(st.val, Const):
                        return True
                    framed.append(st)
            elif isinstance(st, CallS):
                if bad(st.target) or any(bad(e) for _, _, e in st.args):
                    return True
            else:
                if any(bad(e) for e in st.exprs()):
                    return True
        return False
    for b in fn.blocks:
        if stmts(b.stmts) or any(bad(e) for e in b.term.exprs()):
            return True
        if isinstance(b.term, Switch) and stmts(b.term.default):
            return True
    # a stack address kept in the frame can come back through a load the forwarding did not answer, and then
    # be used as an address no constant shows
    if framed:
        spans = [(const_addr(s.addr), const_addr(s.addr) + s.size()) for s in framed]
        for e in all_exprs(fn):
            for c in loads_in(e):
                a = const_addr(c.args[0])
                if a is not None:
                    la, lb = span(c.fn, a)
                    if any(lo < lb and la < hi for lo, hi in spans):
                        return True
    return False


def loads_in(e, out=None):
    out = [] if out is None else out
    if isinstance(e, Call) and e.load:
        out.append(e)
    for c in children(e):
        loads_in(c, out)
    return out


def const_addr(e):
    return e.v & 0xFFFFFFFF if isinstance(e, Const) and e.ty not in X.FLOAT else None


# loads a stored value answers exactly: (store fn, store size, load fn, offset) -> how to read the stored value
def forward(sfn, sval, lfn, off):
    """The value a load at (store address + off) of kind lfn reads from a store of kind sfn of value sval, or None
    when the bytes are not a simple function of it."""
    if sfn == "wr32" and lfn == "rd32" and off == 0:
        return sval
    if sfn == "wrf64" and lfn == "rdf64" and off == 0:
        return sval
    if sfn == "wr16" and lfn == "rd16" and off == 0:
        return X.cast("u16", sval)
    if sfn == "wr8" and lfn == "rd8" and off == 0:
        return X.cast("u8", sval)
    if sfn == "wr64" and lfn == "rd64" and off == 0:
        return sval
    if sfn == "wr64" and lfn == "rd32" and off in (0, 4):
        return X.cast("u32", X.shr(sval, Const(32, "u64")) if off == 0 else sval)
    if sfn == "wr64" and lfn == "rdf64" and off == 0:
        return Call("px_b2f", [sval], "f64")
    if sfn == "wrf64" and lfn == "rd64" and off == 0:
        return Call("px_f2b", [sval], "u64")
    if sfn == "xv_st" and lfn == "xv_ld" and off == 0:
        return sval
    if sfn == "wrf64" and lfn == "rd32" and off in (0, 4):
        b = Call("px_f2b", [sval], "u64")
        return X.cast("u32", X.shr(b, Const(32, "u64")) if off == 0 else b)
    if sfn == "wrf32d" and lfn == "rd32" and off == 0:
        return Call("ppc_single_bits", [sval], "u32")
    if sfn == "wr32" and lfn == "rdf32" and off == 0:
        return Call("px_w2f", [sval], "f32")
    if sfn == "wrf32d" and lfn == "rdf32" and off == 0:
        return Call("px_w2f", [Call("ppc_single_bits", [sval], "u32")], "f32")
    return None


SIZES = {"wr8": 1, "wr16": 2, "wr32": 4, "wr64": 8, "wrf32d": 4, "wrf64": 8, "rd8": 1, "rd16": 2, "rd32": 4,
         "rd64": 8, "rdf32": 4, "rdf64": 8, "rd16r": 2, "rd32r": 4, "wr16r": 2, "wr32r": 4,
         "xv_ld": 16, "xv_st": 16, "xv_ldew": 4, "xv_stew": 4, "xv_steh": 2, "xv_steb": 1,
         "xv_ldv": 16, "xv_stv": 16, "tc_ldg": 8, "tc_stg": 8, "tc_ldf": 8, "tc_stf": 8}   # (the port form's tc_vr / tc_gr / tc_fr slot k: fn_parts; never a stack address)
# vector loads/stores of part of the aligned quadword holding the address (lvlx, lvrx, stvlx, stvrx): they touch
# bytes on both sides of it, so their span is the whole quadword
PARTIAL = {"xv_ldl", "xv_ldr", "xv_stl", "xv_str"}


def span(fn_name, a):
    """(lo, hi) of the bytes an access of kind fn_name at address a may touch."""
    if fn_name in PARTIAL:
        b = a & ~15
        return b, b + 16
    return a, a + SIZES.get(fn_name, 8)    # tc_resv / tc_resv_ok (port form): the reservation of up to a doubleword at a


def children(e):
    if isinstance(e, (Un, Cast)):
        return [e.a]
    if isinstance(e, Bin):
        return [e.a, e.b]
    if isinstance(e, Cond):
        return [e.c, e.a, e.b]
    if isinstance(e, Call):
        return list(e.args)
    return []
