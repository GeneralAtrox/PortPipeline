"""Port-only finite dispatch sets. These never establish a static selector range."""
import bisect
import struct

from . import lift
from .jtable import TABLE_MAX, _mapped, _prev


def _boundaries(ws, w, start):
    # Include references in cases still to be walked. A coincidental byte
    # match can shorten a dispatch, never authorize a new destination.
    end = ws.limit(start) - ws.base
    p = start - ws.base
    while (p := ws.buf.find(b"\xff\x24", p, end)) >= 0:
        if p + 7 <= end and ws.buf[p+2] & 0xc7 == 0x85:
            yield struct.unpack_from("<I", ws.buf, p+3)[0]
        p += 2
    for i in w.insns.values():
        if i.mn == "jmp" and i.ops[0][0] == "m":
            yield i.ops[0][4]
    for a, _ in w.byte_tables.values():
        yield a


def _local_slots(ws, w, start, table):
    limit = ws.limit(start)
    end = min(ws.limit(table), table + 4 * TABLE_MAX, ws.base + len(ws.buf), 1 << 32)
    for other in _boundaries(ws, w, start):
        if table < other < end:
            end = other
    slots = []
    for a in range(table, end - 3, 4):
        t, = struct.unpack_from("<I", ws.buf, a - ws.base)
        if t == 0 and slots and slots[-1]:
            slots.append(())  # retain a hole only between allowed labels
        elif start <= t < limit and not table <= t < end:
            slots.append((t,))
        else:
            break
    if slots and not slots[-1]:
        slots.pop()
    return slots


def _initialized(ws, w, start, ins, walk):
    """A different idiom: a masked selector into a writable, zero-filled
    vector. Recover complete runs of immediate stores in the preceding
    tail caller. Each destination must already be a decoded instruction
    of a handler tailing back to this dispatcher. Rewalk all as local
    labels; no trust in the writable contents or in absence of aliases.
    """
    table = ins.ops[0][4]
    p = _prev(w, ins.addr)
    while p and p.mn == "mov" and p.ops[0][:2] != ("r", ins.ops[0][2]):
        p = _prev(w, p.addr)
    if not p or p.mn != "and" or p.ops != (("r", ins.ops[0][2], 32), ("i", 3, 32)):
        return []
    if not _mapped(ws, table, 16) or ws.buf[table-ws.base:table-ws.base+16] != bytes(16):
        return []
    k = bisect.bisect_left(ws.starts, start)
    if not k or start - ws.starts[k-1] > 4096:
        return []
    init = walk(ws, ws.starts[k-1], checked=False)
    if init.blockers or start not in init.tails:
        return []
    slots = [set() for _ in range(4)]
    handlers = {}
    for p in init.insns.values():
        if p.mn != "mov" or p.ops[0] != ("m", None, None, 1, table, 32):
            continue
        for j, targets in enumerate(slots):
            if (not p or p.mn != "mov" or p.ops[0] != ("m", None, None, 1, table+4*j, 32)
                    or p.ops[1][0] != "i"):
                return []
            t = p.ops[1][1]
            owner = bisect.bisect_right(ws.starts, t) - 1
            if owner < 0 or owner >= k-1 or ws.section(t) != ws.section(start):
                return []
            if owner not in handlers:
                handlers[owner] = walk(ws, ws.starts[owner], checked=False)
            body = handlers[owner]
            if body.blockers or start not in body.tails or t not in body.insns:
                return []
            targets.add(t)
            p = init.insns.get(p.addr+p.size)
    return [tuple(sorted(ts)) for ts in slots] if all(slots) else []


def _inline_slots(ws, w, start, ins):
    """Writable code needs structural evidence beyond a run of pointers.
    Accept adjacent sibling tables or a directly adjacent byte remap.
    The emitted code still validates each live index and destination.
    """
    table = ins.ops[0][4]
    if ws.section(table) != ws.section(start) or table <= ins.addr or table >= ws.limit(start):
        return []
    slots = _local_slots(ws, w, start, table)
    if len(set(slots)) < 2 or not all(slots):
        return []
    prev = _prev(w, ins.addr)
    if not prev:
        return []
    dst = ("r", ins.ops[0][2], 32)
    end = table + 4*len(slots)
    if prev.mn == "movzx" and prev.ops[0] == dst:
        src = prev.ops[1]
        if (src[0] == "m" and src[1] is not None and src[2:] == (None, 1, end, 8)
                and _mapped(ws, end, len(slots))
                and all(v < len(slots) for v in ws.buf[end-ws.base:end-ws.base+len(slots)])):
            return slots
    if prev.mn == "mov" and prev.ops[0] == dst and prev.ops[1][0] == "m":
        for site, count in w.table_sizes.items():
            sibling = w.insns[site]
            if (site < ins.addr and sibling.table and count == len(slots)
                    and sibling.ops[0] == ("m", None, dst[1], 4, table-4*count, 32)):
                return slots
    return []


def recover(ws, w, start, ins, walk):
    o = ins.ops[0]
    if len(o) != 6 or o[5] != 32 or getattr(ws, "info", {}).get("platform") != "win32_x86":
        return None
    table = o[4]
    if table < ws.base or not _mapped(ws, table, 4) or not ws.section(start).get("code"):
        return None
    flags = ws.section(table).get("flags", 0)
    if not flags & 0x40000000 or table in ws.functions:
        return None
    if flags & 0x80000000:
        slots = _initialized(ws, w, start, ins, walk) or _inline_slots(ws, w, start, ins)
    else:
        slots = _local_slots(ws, w, start, table)
    if not slots:
        return None
    w.checked[ins.addr] = slots
    return sorted({t for row in slots for t in row})


def valid(ws, w, start):
    for a, slots in w.checked.items():
        table = w.insns[a].ops[0][4]
        end = table + len(slots)*4
        if any(table < p < end for p in _boundaries(ws, w, start)):
            return False
        if any(i.addr < end and table < i.addr + i.size for i in w.insns.values()):
            return False
        if any(t not in w.insns for t in w.insns[a].table):
            return False
    return True


def emit(ins, slots):
    index = lift.REG32[ins.ops[0][2]]
    trap = "XB_SAVE(c); xb_trap(c, 0x%xu, 0xBAD00001u); return;" % ins.addr
    out = ["{ u32 t;", "if (%s >= %du) { %s }" % (index, len(slots), trap),
           "t = %s; XB_TICK(); switch (t) {" % lift.rd(ins.ops[0])]
    by_target = {}
    for k, row in enumerate(slots):
        for t in row:
            by_target.setdefault(t, []).append("%s == %du" % (index, k))
    for t, tests in by_target.items():
        out.append("case 0x%xu: if (%s) goto L_%08x; break;" % (t, " || ".join(tests), t))
    out.append("default: break; } %s }" % trap)
    return "\n        ".join(out)


def include_helpers(ws, w, start, walk):
    """A hole in an inline table can hide direct calls from discovery.
    Inline short, straight-line, returning helpers in the same code section.
    Keep the missing-call refusal unless their entire graph closes.
    """
    todo = list(w.calls - ws.functions.keys())
    for _ in range(8):
        if not todo:
            return
        t = todo.pop()
        if (t in w.insns or ws.section(t) != ws.section(start)
                or not start < t < start + 0x10000):
            return
        body = walk(ws, t, checked=False)
        if (body.blockers or body.labels or body.tails or body.kernel or body.itail or body.inlined
                or not body.rets or len(body.insns) > 48 or w.insns.keys() & body.insns.keys()
                or any(i.mn == "call" and i.ops[0][0] != "j" for i in body.insns.values())):
            return
        for ins in list(w.insns.values()):
            if ins.mn == "call" and ins.ops[0] == ("j", t):
                back = ins.addr + ins.size
                if back not in w.insns:
                    return
                ins.inline = True
                w.labels.update((t, back))
                for a in body.insns:
                    w.inlined.setdefault(a, set()).add(back)
        w.insns.update(body.insns)
        w.calls.remove(t)
        w.calls.update(body.calls)
        todo.extend(body.calls - ws.functions.keys())
