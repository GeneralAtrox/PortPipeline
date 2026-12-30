"""Evidence from proven Win32 callbacks, argument blocks and dispatch loops."""
from collections import defaultdict
import struct

from x86core.decode import decode, Undecodable


def ins(f, a):
    return decode(f.buf, a - f.base, a) if a in f.ins else None


def linear(f, a, limit):
    for _ in range(limit):
        if a not in f.ins:
            return
        yield ins(f, a)
        n, kind, _ = f.ins[a]
        if kind in "rxbjJ":
            return
        a += n


def mem(r, disp=0):
    return ("m", r, None, 1, disp & 0xffffffff, 32)


def escaped(f, a):
    """Follow a local struct until its address is passed or a REP MOVSD
    copies the field. Do not carry register facts past control transfers."""
    slots, addresses, count, pushed = {}, {}, None, None
    for i in linear(f, a, 160):
        op = i.ops
        if i.mn == "mov":
            dst, src = op
            if dst[0] == "m" and dst[1] == 5 and dst[2] is None:
                if dst[5] != 32 or len(dst) != 6:
                    return
                slots[dst[4]] = src[1] if src[0] == "i" and f.sec(src[1]) else None
            elif dst[0] == "r":
                if dst[1] in (4, 5):
                    return
                addresses.pop(dst[1], None)
                if dst[1] == 1:
                    count = src[1] if src[0] == "i" and dst[2] == 32 else None
        elif i.mn == "lea" and op[1][1:3] == (5, None):
            if op[0][1] == 1:
                count = None
            addresses[op[0][1]] = op[1][4]
        elif i.mn == "push":
            if op[0][0] == "r" and op[0][1] in addresses:
                pushed = addresses[op[0][1]]
        elif i.mn == "call" and pushed is not None:
            # Require a contiguous block, not unrelated locals above it.
            group = []
            while pushed in slots:
                if slots[pushed] is None:
                    break
                group.append(slots[pushed])
                pushed += 4
            if len(group) >= 2:
                yield from group
            return
        elif i.mn == "movs" and op == (32, 0xf3) and count and 6 in addresses:
            start = addresses[6]
            for off, v in slots.items():
                if v and start <= off < start + count * 4:
                    yield v
            return
        elif i.mn not in ("nop", "cld"):
            return


def strided(f, a, table):
    """Prove the stack cursor loop: initialize, jump to the null test,
    increment by one pair on the back edge, call the second field."""
    init = ins(f, a)
    if not init or init.mn != "mov" or init.ops[0][0] != "m":
        return ()
    slot = init.ops[0]
    if slot != mem(5, slot[4]):
        return ()
    j = a + init.size
    if j not in f.ins or f.ins[j][1] != "j":
        return ()
    n, _, test = f.ins[j]
    inc = j + n
    block = list(linear(f, inc, 3))
    if len(block) != 3 or block[2].addr + block[2].size != test:
        return ()
    reg = block[0].ops[0] if block[0].mn == "mov" else None
    if not reg or reg[0] != "r" or [(i.mn, i.ops) for i in block] != [
            ("mov", (reg, slot)), ("add", (reg, ("i", 8, 32))), ("mov", (slot, reg))]:
        return ()
    head = list(linear(f, test, 3))
    if len(head) != 3 or head[0].mn != "mov" or head[0].ops[1] != slot or head[0].ops[0][0] != "r":
        return ()
    if head[1].mn != "cmp" or head[1].ops != (mem(head[0].ops[0][1]), ("i", 0, 32)) or head[2].mn != "je":
        return ()
    end = head[2].ops[0][1]
    if not test < end <= test + 512:
        return ()
    # The test dominates this small loop. Require a real conditional path
    # back to the increment and a reload immediately before the call.
    todo, seen, call, back = [test], set(), False, False
    while todo:
        p = todo.pop()
        if p == inc:
            back = True
        if not test <= p < end or p in seen or p not in f.ins:
            continue
        seen.add(p)
        i = ins(f, p)
        n, k, t = f.ins[p]
        if i.mn == "mov" and i.ops[0] == slot:
            return ()
        if i.mn == "mov" and i.ops[1] == slot and i.ops[0][0] == "r":
            nxt = ins(f, p+n)
            if nxt and nxt.mn == "call" and nxt.ops == (mem(i.ops[0][1], 4),):
                call = True
        if k in "bj":
            todo.append(t)
        if k in "nbcC":
            todo.append(p+n)
    return f.t.pairs(table) if call and back else ()


def records(f, offsets):
    """Recover isolated callbacks in relocated named records and in
    {first, last, array} descriptors with a proven IMUL/indirect-call stride.
    Retain only candidate frame entries, never raw text-shaped integers."""
    if not f.relocs:
        return
    missing = {a: v for a, v in f.words.items() if a in f.relocs and v not in f.ev
               and f.buf[v-f.base:v-f.base+3] == bytes.fromhex("558bec")}
    if not missing:
        return
    # Fixed-offset call through a named record with another string field.
    for cell, v in missing.items():
        for offset in offsets:
            if not 4 <= offset <= 64 or offset % 4:
                continue
            base = cell-offset
            if base in f.relocs and f.t.string(f.t.u32(base)) and any(
                    p in f.relocs and f.t.string(f.t.u32(p)) for p in range(cell+4, cell+20, 4)):
                yield v
                break
    # A load of array from descriptor+8, scaled index and indexed call.
    forms = set()
    for a, (_, k, target) in f.ins.items():
        if k != "C" or len(target) != 6 or target[1] is None or target[2] is None or target[3] != 1:
            continue
        for p in range(a-20, a):
            i = ins(f, p)
            if not i or i.mn != "imul" or len(i.ops) != 3 or i.ops[2][0] != "i":
                continue
            idx, stride = i.ops[0][1], i.ops[2][1]
            if idx not in target[1:3] or not target[4]+4 <= stride <= 128:
                continue
            ptr = target[2] if target[1] == idx else target[1]
            if ptr == idx:
                continue
            for load in linear(f, p+i.size, 4):
                if load.mn != "mov" or load.ops[0][0] != "r" or load.ops[0][1] == idx:
                    break
                if (load.addr + load.size == a and load.mn == "mov" and load.ops[0] == ("r", ptr, 32)
                        and load.ops[1][0] == "m" and load.ops[1] == mem(load.ops[1][1], 8)):
                    forms.add((stride, target[4]))
    for stride, field in forms:
        for slot in f.relocs:
            if not f.t.in_data(slot-8) or not f.t.in_data(slot):
                continue
            first, last, array = (f.t.u32(slot+d) for d in (-8, -4, 0))
            if not first <= last or last-first > 4095 or not f.t.in_data(array):
                continue
            end = array + stride*(last-first+1)
            if not f.t.in_data(end-1):
                continue
            cells = range(array+field, end, stride)
            if not all(f.t.u32(p) == 0 or p in f.relocs and f.sec(f.t.u32(p)) for p in cells):
                continue
            for cell in cells:
                if cell in missing:
                    yield missing[cell]


def jump_table(f, a):
    """Three code addresses in a row are the switch table of a function that
    nothing calls. No instruction sequence starts that way."""
    return a+12 <= f.sec(a)[1] and all(f.sec(f.t.u32(p)) for p in (a, a+4, a+8))


def named(f):
    """Code addresses held by a data word, or named whole by MOV or PUSH in
    proven code. The caller keeps only those where a candidate starts. That is
    no proof of a function, so only the port asks for it. There it replaces the
    checked fallback for CRT initializers and CPU dispatch slots, and still
    runs only when the guest transfers to that exact address."""
    yield from (v for v in f.words.values() if v not in f.ev and not jump_table(f, v))
    for v, sites in f.imms.items():
        if f.sec(v) and v not in f.ev:
            uses = (ins(f, a) for a in sites)
            if any(i and i.mn in ("mov", "push") and i.ops[-1] == ("i", v, 32) for i in uses):
                yield v


def evidence(f):
    """Use proven instruction sites only. Candidate walks must not sponsor
    other candidates. Return the evidence type for each proposed entry."""
    out, registrations, offsets = {}, defaultdict(set), set()
    called_slots = {op for _, k, op in f.ins.values() if k == "C" and len(op) == 6
                    and op == mem(None, op[4]) and f.t.span(op[4], 4)}
    for a, (_, kind, _) in f.ins.items():
        if kind == "C":
            target = ins(f, a).ops[0]
            if len(target) == 6 and target[1] is not None and target[2] is None:
                offsets.add(target[4])
    if f.named_gaps:
        # A pointer into an unclaimed inline jump table can name a gap
        # whose bytes also decode. Only stronger evidence may promote it.
        for v in named(f):
            if v % 4 or not all(f.sec(f.t.u32(v+i) or 0) for i in (0, 4, 8)):
                out[v] = "named-gap"
    out.update(dict.fromkeys(records(f, offsets), "callback-field"))
    for v, sites in f.imms.items():
        if not f.sec(v):
            if f.t.in_data(v) and f.t.in_data(f.t.u32(v) or 0) and f.sec(f.t.u32(v+4) or 0):
                for a in sites:
                    for target in strided(f, a, v):
                        out[target] = "dispatch-pair"
            continue
        for a in sites:
            i = ins(f, a)
            if not i:
                continue
            if i.mn == "mov" and i.ops[0][0] == "m":
                m = i.ops[0]
                if m[1] == 5 and m[2] is None:
                    for target in escaped(f, a):
                        out[target] = "argument-block"
                elif len(m) == 6 and m[1] is not None and m[2] is None and m[4] in offsets:
                    # A matching displacement on an unrelated object is insufficient.
                    for use in linear(f, a+i.size, 12):
                        if use.mn == "call" and use.ops == (m,):
                            out[v] = "callback-field"
                        if use.mn not in ("push", "nop"):
                            break
            elif i.mn == "mov" and i.ops[0][0] == "r" and i.ops[1] == ("i", v, 32):
                # A called initializer may reuse a register for several slots.
                # Only cross straight-line memory stores, never a register write.
                for use in linear(f, a+i.size, 16):
                    if use.mn != "mov" or use.ops[0][0] != "m":
                        break
                    if use.ops[0] in called_slots and use.ops[1] == i.ops[0]:
                        out[v] = "callback-field"
                        break
            elif i.mn == "push":
                name = ins(f, a+i.size)
                if not name or name.mn != "push" or name.ops[0][0] != "i" or not f.t.string(name.ops[0][1]):
                    continue
                call = f.ins.get(name.addr+name.size)
                if call and call[1] == "c":
                    registrations[call[2]].add(v)
    for register, targets in registrations.items():
        # A repeated (name, callback) registration, with the second
        # argument stored at an observed indirect-call offset.
        if len(targets) < 2:
            continue
        for a in f._own(register):
            i = ins(f, a)
            if i.mn == "mov" and i.ops[1] == mem(5, 12) and i.ops[0][0] == "r":
                nxt = ins(f, a+i.size)
                if nxt and nxt.mn == "mov" and nxt.ops[1] == i.ops[0]:
                    m = nxt.ops[0]
                    if len(m) == 6 and m[1] is not None and m[2] is None and m[4] in offsets:
                        out.update(dict.fromkeys(targets, "registration"))
                        break
    return out


def masked_dispatchers(f, relocs):
    """An isolated stack-allocating dispatcher may have no direct caller.
    Require a preceding RET, a full mask, a relocated table reference and
    a relocation at every slot, including unaligned DWORDs."""
    for site in relocs:
        a = site-9
        if a <= f.base or not f.sec(a) or f.buf[a-f.base-1:a-f.base+2] != b"\xc3\x83\xec":
            continue
        try:
            sub, mask, jmp = (decode(f.buf, p-f.base, p) for p in (a, a+3, a+6))
        except (Undecodable, IndexError, struct.error):
            continue
        if sub.size != 3 or mask.size != 3 or mask.mn != "and" or mask.ops[0][0] != "r":
            continue
        if jmp.mn != "jmp" or jmp.size != 7 or jmp.ops[0][:4] != ("m", None, mask.ops[0][1], 4):
            continue
        count = mask.ops[1][1]+1
        table = jmp.ops[0][4]
        if not (2 <= count <= 1024 and not count & (count-1) and f.t.in_data(table)):
            continue
        if all(p in relocs and f.sec(f.t.u32(p)) == f.sec(a) for p in range(table, table+count*4, 4)):
            if f.t.u32(table) == a+13 and not f._embedded(a):
                yield a
