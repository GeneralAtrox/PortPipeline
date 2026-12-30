"""Win32 x87 PE/C1 liveness. Only fast code consumes these facts.

The low two bits of a summary are incoming bits read before a definition.
The next two propagate the corresponding demand at a normal return. A
direct call substitutes its continuation into that transfer function. This
keeps a caller after FNINIT from poisoning another caller's proof.

Imports have an empty allowlist. Even an apparently harmless name may be
a rewritten IAT slot, callback or forwarder. This includes _statusfp,
_status87, _clearfp, _clear87, _controlfp and _control87. An indirect edge
can reach imports and precise continuations outside the static function set.
Image pointer scans alone cannot close that set. Treat both edges as reads.
"""
import re

PE, C1, BOTH = 1, 2, 3
THROUGH = BOTH << 2
KEEP, RESET, CLEAR, ROUND, OP, MEMORY_OP, CALL, RET, READ = range(9)
ARITH = re.compile(r"\b(xb_fop_(?:st|m32|m64)|xb_fsqrt)\(")
FAULT = re.compile(r"\b(?:rd|wr|XB_RD)\d+\(|XB_SAVE|XB_LOAD|XB_TICK|while|return;|xb_(?:trap|import|call|bad)")
STACK_WRITE = re.compile(r"\besp (?:[-+]?=(?!=)|\+\+|--)")
PURE = frozenset("""nop fnop mov movsx movzx lea cmp test and or xor add adc sub sbb
inc dec neg not shl shr sar rol ror bswap clc stc cmc sahf lahf""".split())
STATUS = ("fnstsw", "fstsw")
AH = ("r", 4, 8)
AX = ("r", 0, 16)


def ax_bits(op):
    if op == AH:
        return C1
    if op[:2] == ("r", 0):
        return PE if op[2] == 8 else BOTH
    return 0


def masked(s):
    ops = s.ins.ops
    return (s.mn in ("and", "test") and ops[0] == AH and
            ops[1][0] == "i" and not ops[1][1] & 2)


def condition_only(steps, start, labels):
    """SAHF ignores AH.1 but leaves AX intact. TEST does too. Track the
    two copied bits to kills on *every* path, including after branches.
    An AND clears only the high copy. Do not guess at ABI volatility."""
    if start >= len(steps) or not steps[start].ins:
        return False
    if steps[start].mn != "sahf" and not masked(steps[start]):
        return False
    seen, work = set(), [(start, BOTH)]
    while work:
        i, bits = work.pop()
        if not bits or (i, bits) in seen:
            continue
        seen.add((i, bits))
        if i >= len(steps):
            return False
        s = steps[i]
        if not s.ins or s.segments or FAULT.search(s.text) or s.indirect or s.target is not None:
            return False
        ops = s.ins.ops
        if masked(s):
            if s.mn == "and":
                bits &= ~C1
        elif s.mn == "sahf":
            pass
        elif s.mn in STATUS and ops == (AX,):
            bits = 0
        elif s.mn == "mov" and ops[1][0] in ("i", "r") and not ax_bits(ops[1]) & bits:
            bits &= ~ax_bits(ops[0])
        elif s.mn in ("xor", "sub") and ops[0] == ops[1]:
            bits &= ~ax_bits(ops[0])
        elif ("eax" in s.text or s.ends and not s.gotos or
              s.mn not in PURE and not s.mn.startswith("set") and not s.gotos):
            return False
        work.extend((labels[g], bits) for g in s.gotos)
        if not s.ends:
            work.append((i+1, bits))
    return True


def classify(steps):
    """Run before Program releases decoded operands. Exception boundaries,
    yields and arbitrary guest accesses consume both bits. A memory operand
    may fault BEFORE arithmetic, so it need not observe its own result."""
    labels = None
    for i, s in enumerate(steps):
        mn = s.mn
        s.fsw = READ
        if mn in STATUS:
            if s.ins.ops == (AX,) and not s.segments and not FAULT.search(s.text):
                if labels is None:
                    labels = {g: j for j, step in enumerate(steps) for g in step.labels}
                if condition_only(steps, i+1, labels):
                    s.fsw = KEEP
        elif mn.startswith("f") and ARITH.search(s.text):
            s.fsw = MEMORY_OP if s.segments or FAULT.search(s.text) else OP
        elif s.segments or s.indirect or mn == "raw" or "xb_import(" in s.text:
            continue
        elif s.target is not None:
            if (mn == "call" and not s.ends and "XB_LOAD" in s.text and "setjmp" not in s.text
                    and not s.gotos and "XB_TICK" not in s.text and "return;" not in s.text):
                s.fsw = CALL
            elif mn == "jmp" and s.ends and not s.gotos and s.text.startswith("XB_SAVE(c); xb_call(c,"):
                s.fsw = CALL
        elif mn == "ret" and s.text == "esp += 4u; goto xb_out;":
            s.fsw = RET
        elif FAULT.search(s.text) or STACK_WRITE.search(s.text):
            continue
        elif mn in ("fninit", "finit"):
            s.fsw = RESET
        elif mn in ("fnclex", "fclex"):
            s.fsw = CLEAR
        elif mn in ("fabs", "fchs", "fxch", "fcom", "ftst"):
            s.fsw = ROUND
        elif mn in PURE or (mn.startswith("set") and s.ins.ops[0][0] == "r") or (s.gotos and mn.startswith("j")):
            s.fsw = KEEP


def solve(program, graphs, callers):
    """Solve local branches and then recursive direct calls. Stack depth
    bounds the checked CALL pushes before a kill. No ESP changes, RET n,
    yields or arbitrary stores can occur along such a proof. If the bound
    grows through recursion, fall back to the live form."""
    funcs = program.functions
    opaque = program.opaque | set(program.checked)
    entries = {}
    dead = {}
    # A guest RET may resume through w_continue, a callback or precise
    # dispatch. With any unproved observer there is no closed return set.
    open_returns = bool(opaque) or any(
        s.fsw in (READ, MEMORY_OP) or s.fsw == CALL and s.target not in funcs
        for steps in funcs.values() for s in steps)

    def local(addr, record=False):
        steps, graph = funcs[addr], graphs[addr]
        inputs = {}
        changed = True
        while changed:
            changed = False
            for a, b, succ in reversed(graph):
                mask = depth = 0
                for n in succ:
                    use, bound = inputs.get(n, (0, 0))
                    mask |= use
                    depth = max(depth, bound)
                if not succ:
                    mask = BOTH
                for i in range(b-1, a-1, -1):
                    s = steps[i]
                    op = s.fsw
                    if op == KEEP:
                        continue
                    if op == RET:
                        mask, depth = THROUGH, 0
                    elif op == CALL:
                        if s.ends:
                            mask, depth = THROUGH, 0
                        need, pushes = entries.get(s.target, (BOTH, 0))
                        passed = need >> 2
                        # Count a tail call too. This slightly overestimates
                        # stack use but still guards against a mutated target.
                        depth = min(65, max(pushes + 1, depth if passed else 0))
                        mask = (need & BOTH) | (mask & (passed | (passed << 2)))
                    elif op == RESET:
                        mask = depth = 0
                    elif op == CLEAR:
                        mask &= ~(PE | PE << 2)
                    elif op in (OP, MEMORY_OP, ROUND):
                        if record and op != ROUND:
                            if depth <= 64 and not (mask if open_returns else mask & BOTH):
                                dead[s] = depth, bool(mask & THROUGH)
                            else:
                                dead.pop(s, None)
                        mask &= ~(C1 | C1 << 2)
                    if op in (READ, MEMORY_OP):
                        mask, depth = BOTH, 0
                if inputs.get(a) != (mask, depth):
                    inputs[a] = mask, depth
                    changed = True
        return inputs[0]

    # Begin with every unknown callee observing both. Revisit callers when
    # a stronger summary is available. Cycles with no proof stay live.
    todo = set(funcs) - opaque
    while todo:
        addr = todo.pop()
        result = local(addr)
        if result != entries.get(addr, (BOTH, 0)):
            entries[addr] = result
            todo.update(c for c in callers.get(addr, ()) if c not in opaque)
    for addr, steps in funcs.items():
        if addr not in opaque and any(s.fsw in (OP, MEMORY_OP) for s in steps):
            local(addr, True)
    return dead


def emit(fn, step, text):
    proof = fn.program.dead_fsw.get(step)
    if proof is None:
        return text
    depth, returns = proof
    checks = []
    if depth:
        checks.append(f"!W_WRITE(esp - {4*depth}u, {4*depth}u)")
    if returns:
        checks.append("!W_READ(esp, 4u)")
    guard = ""
    if checks:
        guard = "if (w_watch || " + " || ".join(checks) + ") " + fn.bail(step.at) + " "
    return guard + ARITH.sub(r"\1_dead(", text)
