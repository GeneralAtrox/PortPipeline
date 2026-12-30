"""Compiler helpers that change their caller's stack frame (`__chkstk`, `__EH_prolog`, `__SEH_prolog`, `__SEH_epilog`):
they return with the stack pointer somewhere a callee never leaves it, so a mocked call would make every caller
untestable and a host call could not return. They are translated as part of the caller instead: the call pushes its
return address and jumps, and a return inside the helper goes to the return address it reads, on both sides of the judge.

A helper is recognised by what its code does to the stack pointer, never by a name or an address: a small function without
calls that reaches a return where the stack pointer is not the one it was entered with.
Used where the workspace says so (Workspace.inline_helpers); the original Xbox lists are translated as before."""
SMALL = 48  # instructions
_KNOWN = {}
_LOOKING = []  # a callee is being looked at: its own calls are not (a helper makes none)


def _tracks(insns, start):
    """True unless a return has a proven nonzero ESP delta and all return paths are tracked."""
    seen, work, changed = {}, [(start, 0, None)], False
    while work:
        a, sp, bp = work.pop()
        while a in insns:
            if a in seen:
                if seen[a] != (sp, bp):
                    return True  # conflicting frame states at a join
                break
            seen[a] = (sp, bp)
            i = insns[a]
            mn, o = i.mn, i.ops
            if mn == "ret":
                if sp is None:
                    return True  # an unknown stack pointer is no evidence of a frame helper
                changed |= sp != 0
                break
            if mn is None or mn == "call":
                return True  # not a helper this module takes
            if mn in ("pushseg", "popseg"):
                sp = None if sp is None else sp + (-1 if mn == "pushseg" else 1) * (o[0][2] // 8)
            elif mn == "push":
                sp = None if sp is None else sp - o[0][-1] // 8 if o[0][0] == "r" and len(o[0]) == 3 else sp - 4
            elif mn in ("pushad", "popad"):
                sp = None if sp is None else sp + (-32 if mn == "pushad" else 32)
                if mn == "popad":
                    bp = None
            elif mn == "leave":
                sp, bp = (None if bp is None else bp + 4), None
            elif mn == "pop":
                sp = None if sp is None else sp + (o[0][2] // 8 if o[0][0] == "r" else 4)
                if o[0][:2] == ("r", 5):
                    bp = None
                if o[0][:2] == ("r", 4):
                    sp = None
            elif o and isinstance(o[0], tuple) and o[0][0] == "r" and o[0][2] == 32 and o[0][1] in (4, 5) and mn not in (
                    "cmp", "test"):
                v = None
                if mn in ("add", "sub") and o[1][0] == "i":
                    n = o[1][1] - ((o[1][1] >> 31) << 32)
                    v = sp if o[0][1] == 4 else bp
                    v = None if v is None else v + (n if mn == "add" else -n)
                elif mn == "mov" and o[1][0] == "r":
                    v = {4: sp, 5: bp}.get(o[1][1])
                elif mn == "lea" and o[1][1] in (4, 5) and o[1][2] is None:
                    v = sp if o[1][1] == 4 else bp
                    v = None if v is None else v + o[1][4] - ((o[1][4] >> 31) << 32)
                if o[0][1] == 4:
                    sp = v
                else:
                    bp = v
            elif mn == "xchg" and any(x[:2] == ("r", 4) for x in o):
                sp = None
            if mn == "jmp":
                if o[0][0] != "j":
                    return True
                a = o[0][1]
                continue
            if mn[0] == "j" or mn.startswith("loop"):
                work.append((o[0][1], sp, bp))
            a += i.size
    return not changed


def helper(ws, walk, t):
    """The instructions of the function at t when it is such a helper, else None."""
    key = (id(ws), t)
    if key not in _KNOWN:
        _KNOWN[key] = None
        _LOOKING.append(t)
        try:
            w = walk(ws, t)
        finally:
            _LOOKING.pop()
        if t in ws.functions and len(w.insns) <= SMALL and not (w.blockers or w.calls or w.tails or w.kernel or w.itail) \
                and w.rets and not _tracks(w.insns, t):
            _KNOWN[key] = frozenset(w.insns)
    return _KNOWN[key]


def enter(ws, walk, w, ins, start):
    """At a direct call: True when it is taken into the body (its code is then a label of the walk)."""
    t, back = ins.ops[0][1], ins.addr + ins.size
    code = helper(ws, walk, t) if ws.inline_helpers and not _LOOKING and t != start else None
    if code is None:
        return False
    ins.inline = True
    w.labels.update((t, back))
    for a in code:
        w.inlined.setdefault(a, set()).add(back)
    return True


def call(ins):
    return "wr32(esp - 4u, 0x%xu); esp -= 4u; goto L_%08x;" % (ins.addr + ins.size, ins.ops[0][1])


def ret(ins, backs):
    """A helper's return: to the address it reads; one that is no return address of a call to it stops."""
    cases = " ".join("case 0x%xu: goto L_%08x;" % (t, t) for t in sorted(backs))
    return ("{ u32 t = rd32(esp); esp += %du; switch (t) { %s default: XB_SAVE(c); xb_calli(c, t, 0x%xu); return; } }"
            % (4 + ins.ops[0][1], cases, ins.addr))


def position(buf, base, back, target):
    """Forward CALL over inline bytes to POP r32 / RET. The popped PC
    is data and RET consumes the outer return address, not back."""
    k = target - base
    return (back < target and 0 <= k < len(buf) - 1 and
            buf[k] in (0x58, 0x59, 0x5a, 0x5b, 0x5d, 0x5e, 0x5f) and buf[k+1] == 0xc3)


def converges(ws, w, x, y):
    """TEST AX,imm16 skips a two-byte register MOV on the other path.
    Both streams must already be walked and meet at their next instruction."""
    a, b = w.insns[x], w.insns[y]
    end = x + a.size
    if (not ws.wide or y != x + 2 or y not in w.labels or a.size != 4 or b.size != 2
            or a.mn != "test" or a.ops[0] != ("r", 0, 16) or a.ops[1][0] != "i"
            or b.mn != "mov" or not all(r[0] == "r" and r[2] == 32 for r in b.ops)
            or end not in w.insns or x in w.inlined or y in w.inlined
            or any(k in ws.functions for k in range(x+1, end+1))):
        return False
    w.skip[x] = end
    w.labels.add(end)
    return True


def stacked_dispatch(w, ins):
    """A push of a local continuation and a table element before jumping
    through that table makes RET a computed transfer, not a function exit."""
    from .jtable import _prev
    case = _prev(w, ins.addr)
    if case is None or case.mn != "push":
        return False
    mem = case.ops[0]
    if mem[0] != "m" or mem[1] is not None or mem[3:] != ins.ops[0][3:]:
        return False
    back = _prev(w, case.addr)
    return bool(back and back.mn == "push" and back.ops[0][0] == "i" and back.ops[0][1] in w.insns)


def check_ownership(ws, w):
    order = sorted(w.insns)
    for k, x in enumerate(order):
        end = x + w.insns[x].size
        if ws.wide and any(p in ws.functions for p in range(x+1, end)):
            w.blockers["overlapping instructions"] += 1
        elif k+1 < len(order) and order[k+1] < end and not converges(ws, w, x, order[k+1]):
            w.blockers["overlapping instructions"] += 1
