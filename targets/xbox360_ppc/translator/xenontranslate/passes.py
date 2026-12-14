"""Dataflow passes over the translator's blocks (ir.py), from the lifted form (every register a C local, every
instruction its statements) to C a reader can follow. Each pass keeps the function's observable behaviour in
PortPipeline's model: its return value, its writes to guest memory outside the stack window, and the target and
argument registers of each call, in order.

  propagate  global constant and copy propagation (and constant stack slots: a load from a stack address another
             store last wrote, on every path, is the stored value); branches on constants fold, unreachable blocks go
  dce        assignments nothing reads, and stores to the stack frame no load reads (only while no stack address
             escapes: is passed, stored or computed with rather than used as a load/store address)
  calls      tc_call or tc_callf, from whether r3 or f1 is read after the call
  substitute a value used once, in the same block, moves into its use (never across a store, call or load hazard)

The entry state is PortPipeline's: every register 0 but the parameters and the fixed ones the entry block sets.
"""
from __future__ import annotations

from .pass_ir import (
    struct, defaultdict, X, Bin, Call, Cast, Cond,
    Const, Un, Var, Assign, CallS, Comment, Goto, If,
    Ret, Store, Switch, FLOAT_REG, zero, rebuild, fold_call, subst_vars,
    Fn, stmt_exprs, all_exprs, remove_unreachable, fold_branches, merge_blocks, in_stack, stack_escapes,
    loads_in, const_addr, forward, SIZES, PARTIAL, span, children,
)
# --------------------------------------------------------------------------------------- constant propagation
from .pstate import State  # noqa: E402  (its own file: the size cap)


def simple(e):
    return isinstance(e, (Const, Var)) or (isinstance(e, Cast) and isinstance(e.a, Var) and e.ty not in X.FLOAT
                                           and e.a.ty not in X.FLOAT)


class Propagator:
    def __init__(self, fn, entry_vals, track_stack):
        self.fn, self.entry_vals, self.track = fn, entry_vals, track_stack

    def read(self, st: State, e):
        def f(x):
            if isinstance(x, Var):
                return st.v.get(x.name)
            if self.track and x.load:
                a = const_addr(x.args[0])
                if a is None or not in_stack(self.fn, a):
                    return None
                if x.fn not in SIZES:
                    return None
                n = SIZES[x.fn]
                for sa, (sfn, sval) in st.m.items():
                    off = a - sa
                    if 0 <= off and off + n <= SIZES[sfn]:
                        return forward(sfn, sval, x.fn, off)
                if n == 8 and x.fn in ("rd64", "rdf64"):
                    hi, lo = st.m.get(a), st.m.get(a + 4)
                    if hi and lo and hi[0] == "wr32" and lo[0] == "wr32":
                        w = X.bor(X.shl(X.cast("u64", hi[1]), Const(32, "u64")), X.cast("u64", lo[1]))
                        w = X.binop("|", X.binop("<<", X.cast("u64", hi[1]), Const(32, "u64"), "u64"),
                                    X.cast("u64", lo[1]), "u64")
                        return w if x.fn == "rd64" else Call("px_b2f", [w], "f64")
                return None
            return None
        return rebuild(e, f)

    def store(self, st: State, s: Store):
        a = const_addr(s.addr)
        if a is None:
            if s.fn == "px_q":
                st.clear_m()
            return
        lo, hi = span(s.fn, a) if (s.fn in SIZES or s.fn in PARTIAL) else (a, a + s.size())
        for sa in [k for k, (sfn, _) in st.m.items() if k < hi and lo < k + SIZES[sfn]]:
            st.del_m(sa)
        if self.track and in_stack(self.fn, a) and simple(s.val) and s.fn in SIZES:
            st.set_m(a, (s.fn, s.val))

    def transfer(self, st: State, sts, rewrite):
        for s in sts:
            if isinstance(s, Comment):
                continue
            new = [self.read(st, e) for e in s.exprs()]
            if rewrite:
                s.set_exprs(new)
            if isinstance(s, Assign):
                st.kill(s.dst)
                val = new[0]
                if isinstance(val, Const) or (simple(val) and s.dst not in val.vars()
                                              and X.INT_BITS.get(val.ty, 64) == X.INT_BITS.get(self.fn.ty(s.dst), 64)
                                              and (val.ty in X.FLOAT) == (self.fn.ty(s.dst) in X.FLOAT)):
                    st.set_v(s.dst, val)
            elif isinstance(s, Store):
                self.store(st, s)
            elif isinstance(s, CallS):
                for w in s.writes():
                    st.kill(w)

    def run(self):
        fn = self.fn
        fn.index()
        order = [b.label for b in fn.blocks]
        ins = {order[0]: State(self.entry_vals)}
        outs = {}
        work = list(order)
        inq = set(order)
        rounds = 0
        while work:
            rounds += 1
            if rounds > 200000:
                raise RuntimeError("propagation does not settle")
            lab = work.pop(0)
            inq.discard(lab)
            b = fn.by[lab]
            if lab == order[0]:
                st = State(self.entry_vals)
                for p in fn.preds[lab]:
                    if p in outs:
                        st = st.meet(outs[p])
            else:
                ps = [outs[p] for p in fn.preds[lab] if p in outs]
                if not ps:
                    continue
                st = ps[0]
                for p in ps[1:]:
                    st = st.meet(p)
            ins[lab] = st
            out = st.copy()
            self.transfer(out, b.stmts, False)
            if lab not in outs or outs[lab] != out:
                outs[lab] = out
                for s in b.term.succs():
                    if s not in inq:
                        work.append(s)
                        inq.add(s)
        for b in fn.blocks:
            if b.label not in ins:
                continue
            st = ins[b.label].copy()
            self.transfer(st, b.stmts, True)
            b.term.set_exprs([self.read(st, e) for e in b.term.exprs()])
            if isinstance(b.term, Switch):
                st2 = st.copy()
                st2.kill("g_")
                self.transfer(st2, b.term.default, True)


# -------------------------------------------------------------------------------------------------- liveness
def stmt_reads(s):
    return s.reads()


def liveness(fn):
    """live-in per block label."""
    fn.index()
    use, kill = {}, {}
    for b in fn.blocks:
        live = set(b.term.reads())
        for s in reversed(b.stmts):
            live -= s.writes()
            live |= s.reads()
        use[b.label] = live
    live_in = {b.label: set() for b in fn.blocks}
    changed = True
    rounds = 0
    while changed:
        rounds += 1
        changed = False
        for b in reversed(fn.blocks):
            out = set()
            for s in b.term.succs():
                out |= live_in[s]
            live = out | b.term.reads()
            for s in reversed(b.stmts):
                live -= s.writes()
                live |= s.reads()
            if live != live_in[b.label]:
                live_in[b.label] = live
                changed = True
        if rounds > 10000:
            raise RuntimeError("liveness does not settle")
    return live_in


def live_out(fn, live_in, b):
    out = set()
    for s in b.term.succs():
        out |= live_in[s]
    return out | b.term.reads()


def dce(fn):
    changed = False
    live_in = liveness(fn)
    for b in fn.blocks:
        live = live_out(fn, live_in, b)
        keep = []
        for s in reversed(b.stmts):
            if isinstance(s, Assign) and s.dst not in live and s.dst not in fn.protect:
                changed = True
                continue
            if isinstance(s, Comment):
                keep.append(s)
                continue
            live -= s.writes()
            live |= s.reads()
            keep.append(s)
        keep.reverse()
        b.stmts = keep
    return changed


def stack_dce(fn):
    """Stores to the stack window that no load can read (the frame never escapes, so every load from it has a
    constant address)."""
    if stack_escapes(fn):
        return False
    loads = []

    def find(e):
        if isinstance(e, Call) and e.load:
            loads.append(e)
        for c in children(e):
            find(c)
    for e in all_exprs(fn):
        find(e)
    spans = []
    for c in loads:
        a = const_addr(c.args[0])
        if a is None:
            if in_stack_possible(fn, c.args[0]):
                return False
            continue
        spans.append(span(c.fn, a))
    changed = False
    for b in fn.blocks:
        keep = []
        for s in b.stmts:
            if isinstance(s, Store) and (s.fn in SIZES or s.fn in PARTIAL):
                a = const_addr(s.addr)
                sl, sh = span(s.fn, a) if a is not None else (0, 0)
                if a is not None and in_stack(fn, a) and not any(lo < sh and sl < hi for lo, hi in spans):
                    changed = True
                    continue
            keep.append(s)
        b.stmts = keep
    return changed


def in_stack_possible(fn, e):
    """A non-constant address can only reach the frame through an escaped stack address (checked first), so never."""
    return False


# ------------------------------------------------------------------------------------------------ substitution
def count_uses(fn):
    n = defaultdict(int)

    def walk(e):
        if isinstance(e, Var):
            n[e.name] += 1
        for c in children(e):
            walk(c)
    for e in all_exprs(fn):
        walk(e)
    return n


def defs(fn):
    d = defaultdict(int)
    for b in fn.blocks:
        for s in b.stmts:
            for w in s.writes():
                d[w] += 1
        if isinstance(b.term, Switch):
            for s in b.term.default:
                for w in s.writes():
                    d[w] += 1
    return d


def has_call(e):
    if isinstance(e, Call) and not e.load and e.fn.startswith("tc_"):
        return True
    return any(has_call(c) for c in children(e))


def occurrences(e, name):
    if isinstance(e, Var):
        return int(e.name == name)
    return sum(occurrences(c, name) for c in children(e))


def dead_after(sts, j, term, name, live):
    """name is not read again after statement j of this block (j == len(sts): the terminator) before it is
    written, nor live out of the block."""
    if j < len(sts) and name in sts[j].writes():
        return True
    for k in range(j + 1, len(sts)):
        if name in sts[k].reads():
            return False
        if name in sts[k].writes():
            return True
    if j < len(sts) and name in term.reads():
        return False
    return name not in live


def substitute(fn, max_size=40):
    """x = e; ... use(x) -> use(e) when the use is the next read of x in this block, reads x once, and x is dead
    after it; nothing between them writes what e reads, and (when e loads) nothing between them stores or calls."""
    changed = False
    live_in = liveness(fn)
    for b in fn.blocks:
        sts = b.stmts
        live = set()
        for x in b.term.succs():
            live |= live_in[x]
        i = 0
        while i < len(sts):
            s = sts[i]
            if not (isinstance(s, Assign) and s.e.size() <= max_size) or s.dst in s.e.vars():
                i += 1
                continue
            reads = s.e.vars()
            loads = s.e.has_load()
            target = None
            for j in range(i + 1, len(sts) + 1):
                cand = sts[j] if j < len(sts) else b.term
                if s.dst in cand.reads():
                    target = j
                    break
                if j == len(sts):
                    break
                w = cand.writes()
                if w & reads or s.dst in w:
                    break
                if loads and isinstance(cand, (Store, CallS)):
                    break
            if target is None:
                i += 1
                continue
            cand = sts[target] if target < len(sts) else b.term
            if target == len(sts) and isinstance(cand, Switch):
                i += 1
                continue
            if sum(occurrences(e, s.dst) for e in cand.exprs()) != 1 or not dead_after(sts, target, b.term, s.dst,
                                                                                         live):
                i += 1
                continue
            m = {s.dst: s.e}
            cand.set_exprs([subst_vars(e, m) for e in cand.exprs()])
            del sts[i]          # (the moved value's own uses are unchanged in number)
            changed = True
    return changed


# ---------------------------------------------------------------------------------------------------- driver
def optimise(fn, entry_vals, notes, returns=None, rounds=30, port=False, keep_stack=False):
    for _ in range(rounds):
        changed = False
        track = not stack_escapes(fn)
        Propagator(fn, entry_vals, track).run()
        changed |= fold_branches(fn)
        changed |= remove_unreachable(fn)
        changed |= merge_blocks(fn)
        changed |= dce(fn)
        if not keep_stack:      # the exit-state form compares the stack bytes written (exit_form.py)
            changed |= stack_dce(fn)
        if not changed:
            break
    from .other_result import choose_calls; choose_calls(fn, notes, returns, port)  # noqa: E702  (in its own file: the 400-line cap)
    dce(fn)
    for _ in range(rounds):
        if not substitute(fn):
            break
    dce(fn)
