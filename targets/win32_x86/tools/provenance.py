"""Independent executable evidence where a hint/name word resembled a VA."""
from x86core import func, workspace


def recover(f, candidates):
    """Never count a name cell as a pointer. Recheck the target itself.

    Retain an already reached aligned loop entry only with both the jump
    over its alignment and a decoded back edge. For disjoint candidates
    require padding on both sides and a complete callee-cleanup body.
    """
    if not candidates:
        return
    ws = workspace.Workspace.__new__(workspace.Workspace)
    ws.buf, ws.base, ws.wide = f.buf, f.base, True
    ws.sections = [dict(s, vsize=s.get("vsize", s["rawsize"])) for s in f.sections]
    ws.functions = dict.fromkeys(f.ev, {})
    ws.starts = sorted(f.ev)
    for a in sorted(candidates):
        if (a in f.ev or a in f.rejected or a in f.parts or a in f.inner or a in f.literals
                or a % 16 or f.cov[a-f.base] in (2, 3)):
            continue
        if a in f.ins:
            if loop_entry(f, a):
                yield a
        elif padded_frame(f, ws, a) and not f.flow(a, False)[0]:
            yield a


def loop_entry(f, a):
    if a - f.sec(a)[0] < 16 or f.cov[a-1-f.base] or not f.loop_pad(a):
        return False
    forward = back = False
    for pc, (n, kind, target) in f.ins.items():
        if (kind == "j" and target == a and 0 < a-pc-n < 16
                and not any(f.cov[pc+n-f.base:a-f.base])):
            forward = True
        if kind == "b" and target == a and pc > a and f.sec(pc) == f.sec(a):
            back = True
    return forward and back


def padded_frame(f, ws, a):
    """A stack argument, uniform RET n and no other exits or holes."""
    o = a-f.base
    if (a-f.sec(a)[0] < 2 or f.buf[o-2:o] not in (b"\xcc\xcc", b"\x90\x90")
            or f._embedded(a) or f.buf[o] in (0, 0x90, 0xcc)):
        return False
    w = func.walk(ws, a)
    if w.blockers or w.itail or w.tails or len(w.rets) != 1 or w.skip:
        return False
    cleanup, = w.rets
    if not cleanup or cleanup % 4 or cleanup > 256:
        return False
    end, argument, pushed = a, False, 0
    for pc, p in sorted(w.insns.items()):
        if pc != end or p.stop or p.table is not None:
            return False
        end = pc+p.size
        if not argument:
            if p.mn == "push" and p.ops[0][0] == "r" and p.ops[0][2] == 32:
                pushed += 4
            elif p.mn in ("mov", "fcom"):
                src = p.ops[1] if p.mn == "mov" else p.ops[0]
                argument = (len(src) == 6 and src[:4] == ("m", 4, None, 1) and src[5] == 32
                            and 4 <= src[4]-pushed <= cleanup and not src[4] % 4)
                if p.mn == "mov" and p.ops[0] == ("r", 4, 32):
                    return False
            elif p.mn != "fld":
                return False
    pad = -end % 16
    return (argument and pad and not any(f.cov[o:end-f.base])
            and f.buf[end-f.base:end-f.base+pad] in (b"\xcc"*pad, b"\x90"*pad))
