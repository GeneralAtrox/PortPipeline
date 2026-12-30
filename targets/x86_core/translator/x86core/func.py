"""Walk direct edges and proved tables. Shared blocks beyond other entries remain reachable via local edges."""
import collections

from . import byte_switch, checked as checked_dispatch, emit_call, balance, inline, lift, lift_seg, lift_mmx, lift_sse, ranges, wide
from .decode import Undecodable, decode
from .decode_bits import PORT, atomic
from .dispatch import closed_table, edge_table, checked_table, variant
from .lift_one import lift_one
from .jtable import _prev, _table, inline_dispatch, resolve, taken_dispatch, valid_chain

LOOPS = ("loop", "loope", "loopne")


class Walk:
    def __init__(self):
        self.insns, self.blockers = {}, collections.Counter()
        self.labels, self.calls, self.tails, self.rets = set(), set(), set(), set()
        self.kernel, self.itail = {}, False  # import call sites -> (name, kind, purge); an indirect tail jump was seen
        self.falls, self.jtails, self.chains = {}, set(), {}  # falls into a start; jcc tail calls; table proofs
        self.byte_tables = {}  # dispatch address -> (start, end) of its proven byte remap
        self.table_sizes, self.table_first = {}, {}  # exclusive upper and inclusive lower slot indices
        self.table_equal = {}  # inclusive bound checked by JE directly to the dispatch
        self.inlined = {}  # instructions of a frame helper taken into the body (inline.py) -> its return addresses
        self.table_taken, self.skip, self.guarded = set(), {}, set()


def walk(ws, start, limit=None, *, checked=True):
    w, deep = Walk(), PORT or ws.wide
    w.checked, allow_checked = {}, PORT and checked
    sec = ws.section(start)
    sealed = getattr(ws, "sealed_leaf", False) and sec and not sec["code"]
    lo, hi = (sec["va"], sec["va"] + min(sec["vsize"], sec["rawsize"])) if sec else (start, start)

    def separate(t):
        return t in ws.functions and (not PORT or ws.functions[t].get("loop_owner") != start)

    def inside(t):  # a jump target the body walks on to; another function start is a tail call instead
        return t == start or (lo <= t < hi and not separate(t)) or t in w.labels

    def prove(a, pend):
        i = w.insns[a]
        if sealed:
            return byte_switch.table(ws, w, start, i, lo, hi)
        if a in w.guarded:
            return checked_table(ws, w, start, i, lo, hi)
        t = edge_table(ws, w, start, i, lo, hi) if pend is None else resolve(ws, w, i, pend, lo, hi, start)
        return ranges.table(ws, w, start, i, lo, hi) if t is None and ws.wide else t

    w.seh = ws.exception_owner(start) if PORT and hasattr(ws, "exception_owner") else None
    terminal = getattr(ws, "terminal_call", None) if PORT else None
    w.terminal = w.seh.terminal if w.seh else set()
    work, pending, proven = [start], {}, {}
    if w.seh:
        w.labels.update([start, *w.seh.roles])
        work = [*w.seh.roles, start]
    while True:
        while work:
            a, prev = work.pop(), None
            while a not in w.insns:
                if not lo <= a < hi:
                    w.blockers["runs out of its body"] += 1
                    break
                if a != start and separate(a) and a not in w.labels and prev is not None:
                    w.falls[prev.addr] = a
                    w.tails.add(a)
                    break
                try:
                    ins = decode(ws.buf, a - ws.base, a)
                except (Undecodable, IndexError):
                    w.blockers["undecodable bytes"] += 1
                    break
                # The XDK debugger service returns past its trailing breakpoint.
                if ins.mn == "int2d" and ws.buf[a - ws.base + ins.size:a - ws.base + ins.size + 1] == b"\xcc":
                    ins.size += 1
                if ws.wide and ins.mn is None:
                    wide.meaning(ws, ins)
                w.insns[a], prev = ins, ins
                mn = ins.mn
                if mn is None:
                    w.blockers[ins.why] += 1
                    if ins.stop:
                        break
                elif mn == "ret":
                    if a not in w.inlined:
                        w.rets.add(ins.ops[0][1])
                    break
                elif mn in ("jmp", "call") and ins.ops[0][0] != "j":
                    if sealed and mn == "jmp":
                        pending[a] = None
                        break
                    kind = emit_call.indirect_kind(ws, ins)
                    if kind == "jmp [jump table]" and inline.stacked_dispatch(w, ins):
                        w.blockers["stacked dispatch needs guest RET continuations"] += 1
                    if ws.wide and mn == "jmp" and variant(w, ins):
                        w.guarded.add(a)
                        pending[a] = None
                        break
                    if kind == "jmp [jump table]":
                        ins.table = _table(ws, w, ins, lo, hi, port=deep)
                        if deep and ins.table is None:
                            ins.table = taken_dispatch(ws, w, ins, lo, hi)
                        if deep and ins.table is None:
                            ins.table = inline_dispatch(ws, w, ins, start)
                        if isinstance(ins.table, tuple):  # bound in a register: proven once the walk is done
                            pending[a], ins.table = ins.table, None
                        elif deep and ins.table is None:
                            pending[a] = None
                        elif ins.table is None:
                            w.blockers["jmp [jump table]: bounds not proven"] += 1
                        else:
                            w.labels.update(ins.table)
                            work.extend(ins.table)
                        break
                    if kind.endswith("[%s]" % ws.IMPORT):
                        e = ws.import_at(ins.ops[0][4])
                        if e is None or e[1] != "code":
                            w.blockers[kind + ": not a function"] += 1
                        else:
                            w.kernel[a] = e
                    if mn == "jmp":
                        w.itail = True
                        break
                elif mn == "jmp":
                    t = ins.ops[0][1]
                    if inside(t):
                        w.labels.add(t)
                        a = t
                        continue
                    if t in ws.functions:
                        w.tails.add(t)
                    else:
                        w.blockers["jmp out of body, not to a function start"] += 1
                    break
                elif mn == "call":
                    if w.seh and a + ins.size == ins.ops[0][1] and inside(a + ins.size):
                        # CALL $+5 pushes the guest PC and falls directly into the next block.
                        ins.inline = True
                        w.labels.add(a + ins.size)
                    elif w.seh and w.seh.roles.get(ins.ops[0][1]) == "cleanup":
                        ins.local_cleanup = True  # xbref follows the owned subroutine, too
                    elif ws.inline_helpers and inside(ins.ops[0][1]) and inline.position(ws.buf, ws.base, a + ins.size, ins.ops[0][1]):
                        ins.inline, a = True, ins.ops[0][1]
                        w.labels.add(a)
                        continue
                    elif inline.enter(ws, walk, w, ins, start):
                        work.append(ins.ops[0][1])
                    else:
                        w.calls.add(ins.ops[0][1])
                        if a in w.terminal or (terminal and terminal(ins.ops[0][1], a + ins.size)):
                            w.terminal.add(a)
                            break
                elif mn[0] == "j" or mn in LOOPS:
                    t = ins.ops[0][1]
                    if inside(t):
                        w.labels.add(t)
                        work.append(t)
                    elif t in ws.functions:
                        w.jtails.add(a)
                        w.tails.add(t)
                    else:
                        w.blockers["jcc out of body"] += 1
                else:
                    try:
                        lift_one(ins)
                    except lift.Unsupported as e:
                        w.blockers[str(e)] += 1
                    if ins.stop:  # int3, hlt: the port's trap does not come back
                        break
                a += ins.size
        for a in list(pending):
            t = prove(a, pending[a])
            if t is not None:
                w.insns[a].table, proven[a] = t, pending.pop(a)
                w.labels.update(t)
                work.extend(t)
        if not work and allow_checked and not sealed:
            for a in list(pending):
                t = checked_dispatch.recover(ws, w, start, w.insns[a], walk)
                if t:
                    pending.pop(a)
                    w.insns[a].table = t
                    w.labels.update(t)
                    work.extend(t)
        if not work:
            break
    for a, pend in proven.items():  # the whole body walked: the register still holds the same bound
        checked = prove(a, pend)
        if checked != w.insns[a].table and not (not sealed and a not in w.guarded and pend is None and checked is None
                                                and closed_table(ws, w, start, w.insns[a])) and not (
                not sealed and allow_checked and checked_dispatch.recover(ws, w, start, w.insns[a], walk) == w.insns[a].table):
            w.blockers["jmp [jump table]: bounds not proven"] += 1
    if pending:
        w.blockers["jmp [jump table]: bounds not proven"] += len(pending)
    if w.checked and not w.blockers:
        checked_dispatch.include_helpers(ws, w, start, walk)
    inline.check_ownership(ws, w)
    if any(proven.get(a, True) is not None and not valid_chain(w, start, a, ch) and not (
            ws.wide and ranges.table(ws, w, start, w.insns[a], lo, hi) == w.insns[a].table) for a, ch in list(w.chains.items())):
        w.blockers["jmp [jump table]: bounds not proven"] += 1
    if w.checked and not checked_dispatch.valid(ws, w, start):
        w.blockers["invalid checked dispatch"] += 1
    if w.falls and any(f in w.labels for f in w.falls.values()):
        w.blockers["falls into a start it also jumps to"] += 1
    if w.seh:
        w.seh.check(w)
    return w


_PURGE, _FDELTA = {}, {}
_FATAL = ("runs out of its body", "undecodable bytes", "overlapping instructions")


def purge(ws, target, depth=0, visiting=frozenset()):
    """Bytes removed by ret N. All returns and tail callees must agree."""
    if depth >= 8 or target in visiting or ws.section(target) is None:
        return None
    # Even a successful proof may need more depth than another caller has left.
    key = (id(ws), target, depth)
    if key in _PURGE:
        return _PURGE[key]
    w = walk(ws, target, ws.limit(target))
    vals = set(w.rets)
    for t in w.tails:
        val = purge(ws, t, depth + 1, visiting | {target})
        if val is None:
            return None
        vals.add(val)
    if w.itail or len(vals) != 1:
        return None
    _PURGE[key] = vals.pop()
    return _PURGE[key]


def fdelta(ws, target, depth=0, visiting=frozenset()):
    """Callee x87 stack change (+1 returns st0, -1 consumes it). Cache only completed proofs."""
    if depth > 6 or target in visiting or ws.section(target) is None:
        return None
    key = (id(ws), target, depth)
    if key in _FDELTA:
        return _FDELTA[key]
    w = walk(ws, target, ws.limit(target))
    if any(k in w.blockers for k in _FATAL):
        return None
    seen, work, out = {}, [(target, 0)], set()
    while work:
        a, d = work.pop()
        while True:
            ins = w.insns.get(a)
            if a in seen or ins is None:
                if seen.get(a) != d:
                    return None
                break
            seen[a] = d
            if ins.fx is not None:
                if ins.fx[1] is None:
                    return None
                d += ins.fx[1]
            mn = ins.mn
            if mn is None:
                if ins.stop:
                    break
            elif mn == "ret":
                out.add(d)
                break
            elif mn in ("jmp", "call"):
                o = ins.ops[0]
                if o[0] != "j":
                    if ins.table is not None:
                        work.extend((t, d) for t in ins.table)
                        break
                    if a not in w.kernel:
                        return None
                    if mn == "jmp":
                        out.add(d)
                        break
                elif mn == "jmp" and o[1] in w.insns:
                    a = o[1]
                    continue
                else:
                    sub = fdelta(ws, o[1], depth + 1, visiting | {target})
                    if sub is None:
                        return None
                    d += sub
                    if mn == "jmp":
                        out.add(d)
                        break
            elif mn[0] == "j" or mn in LOOPS:
                work.append((ins.ops[0][1], d))
            a += ins.size
    if len(out) != 1:
        return None
    _FDELTA[key] = out.pop()
    return _FDELTA[key]


class Result:
    def __init__(self, addr, w):
        self.addr, self.walk, self.c = addr, w, None
        self.blockers = dict(w.blockers)
        self.flags = {}    # addr -> (kind, defined, undefined, read)
        self.purges = {}   # callee -> bytes or None
        self.sites = {}    # indirect call site -> bytes or None
        self.uses_xmm = self.uses_x87 = False
        self.fdeltas = {}  # ("T", callee) or ("S", site) -> x87 stack depth change, where known

    @property
    def why(self):
        """The contract's one-line reason: the most frequent blocker."""
        return "not translated: " + max(self.blockers, key=lambda k: (self.blockers[k], k))


def translate(ws, addr):
    """Result for the function at addr: .c holds the C when there is no blocker."""
    assert addr in ws.functions, "%08x is not a function of the catalog" % addr
    w = walk(ws, addr, ws.limit(addr))
    res = Result(addr, w)
    for k, n in ws.blockers(addr, w).items():
        res.blockers[k] = res.blockers.get(k, 0) + n
    if res.blockers:
        return res
    name = ws.functions[addr]["names"][0] if ws.functions[addr].get("names") else ""
    res.uses_xmm = any(isinstance(o, tuple) and o[0] == "x" for i in w.insns.values() for o in i.ops)
    def _callee(t):
        res.purges[t] = purge(ws, t)
        fd = fdelta(ws, t)
        if fd is not None:
            res.fdeltas["T", t] = fd
        return t
    mmx = any(i.mn in lift_mmx.HANDLERS and not lift_mmx.packed(i) for i in w.insns.values())
    packed = mmx or any(lift_mmx.packed(i) for i in w.insns.values())
    sse = any(i.mn in lift_sse.HANDLERS for i in w.insns.values())
    out = ['#include "xb_rt.h"'] + (['#include "xb_mmx.h"'] if packed else ['#include "xb_sse.h"'] if sse else []) + ["", "/* %08x %s */" % (addr, name.replace("*/", "* /")),
           "void xb_fn_%08x(XbCpu *c)" % addr, "{", "    XB_ENTER(c);"]
    if any(i.mn in lift_sse.lift_simd.FP for i in w.insns.values()):
        out.insert(1, '#include "../../x86_core/runtime/xb_simd.h"')
    if any(i.mn in ("rcpss", "rcpps") for i in w.insns.values()):
        out.insert(1, "#include <xmmintrin.h>")
    low = min(w.insns) < addr  # the body holds shared code below the entry: start at the entry, not the lowest address
    if w.seh:
        out[-3:] = w.seh.prologue()
    elif low:
        out.append("    goto L_%08x;" % addr)
    for a in sorted(w.insns):
        ins = w.insns[a]
        if a in w.labels or (low and a == addr):
            out.append("L_%08x:" % a)
        mn, fl = ins.mn, lift.NONE
        if mn == "ret" and w.inlined.get(a):
            text = inline.ret(ins, w.inlined[a])
        elif ins.inline:
            text = inline.call(ins)
        elif w.seh and a in w.seh.returns:
            text = w.seh.part_return(a)
        elif w.seh and mn == "call" and ins.ops[0][0] == "j" and w.seh.roles.get(ins.ops[0][1]) == "cleanup":
            text = w.seh.local_call(ins)
        elif mn == "ret":
            text = "esp += %du; goto xb_out;" % (4 + ins.ops[0][1])
        elif mn in ("call", "jmp") and ins.ops[0][0] == "j" and (mn == "call" or (
                mn == "jmp" and ins.ops[0][1] in w.tails and ins.ops[0][1] not in w.labels)):
            t = _callee(ins.ops[0][1])
            text = emit_call.direct(ins, t)
            if a in w.terminal:
                text += " xb_trap(c, 0x%xu, 6u); return;" % a
        elif mn in ("call", "jmp") and ins.ops[0][0] != "j":
            text = emit_call.indirect(ws, w, res, ins)
        elif mn == "jmp":
            text = "%sgoto L_%08x;" % ("XB_TICK(); " if ins.ops[0][1] <= a else "", ins.ops[0][1])
        elif mn[0] == "j" or mn in LOOPS:
            t = ins.ops[0][1]
            if mn in LOOPS:
                pre, e, reads = lift.loop(ins)
            else:
                (e, reads), pre = lift.cond(mn[1:]), ""
            go = ("XB_SAVE(c); xb_call(c, 0x%xu); return;" % _callee(t) if a in w.jtails else
                  "%sgoto L_%08x;" % ("XB_TICK(); " if t <= a else "", t))
            text = "%sif (%s) { %s }" % (pre, e, go)
            fl = (0, 0, 0, reads)
        else:
            text, fl = lift_one(ins)
            if ws.wide and mn in ("mov", "lea") and text in wide.SELF_MOVES:
                text = ";"  # VC alignment no-op, avoid clang's self-assignment diagnostic
        if a in w.skip:
            text += " goto L_%08x;" % w.skip[a]
        if w.seh and ("rd" in text or "wr" in text or atomic(ins) or mn == "cmpxchg8b"):
            text = "XB_SAVE(c); " + text  # fault context before guest memory access
        res.flags[a] = fl
        out.append("    /* %08x %s */ %s" % (a, mn, lift_seg.guard(ins, text) if ws.threads else text))
        if a in w.falls:
            out.append("    XB_SAVE(c); xb_call(c, 0x%xu); return; /* falls into the next function */" % _callee(w.falls[a]))
    out += (["xb_out:", "    XB_SAVE(c);"] if w.rets else []) + ["}", ""]
    if not any("XB_SAVE" in ln for ln in out):  # a body that never leaves (`jmp $`): its registers are never stored
        out.insert(out.index("    XB_ENTER(c);") + 1, "    (void)eax, (void)ecx, (void)edx, (void)ebx, (void)esp, (void)ebp, (void)esi, "
                   "(void)edi, (void)cf, (void)pf, (void)af, (void)zf, (void)sf, (void)of, (void)df;")
    # MMX registers are the x87 registers (lift_mmx.py): an MMX function's x87 state is compared like an x87 one's
    res.uses_x87 = mmx or any(i.fx is not None for i in w.insns.values()) or any(res.fdeltas.values())
    if ws.wide:
        for known, found in zip((res.purges, res.sites), balance.solve(w, addr, res.purges, res.sites)):
            known.update(found)
    res.c = "\n".join(out)
    return res
