"""Prove a closed displacement setter reached by CALL in a non-code PE section.

Only the setter gets a catalogue entry. The consumers provide evidence of
operand boundaries, never executable ranges. They may have other mutations
(including opcode writes), so a transfer to any consumer remains unproved.
"""
import re
import struct

from x86core.decode import decode, Undecodable
from x86core.decode_bits import PORT

# Save frame and EAX, load the first argument, store only through absolute
# DWORD operands, restore EAX and the frame, and return to the caller.
SETTER = re.compile(rb"\x55\x8b\xec\x50\x8b\x45\x08((?:\xa3....){2,16})\x58\xc9\xc3", re.S)
CONSUMER = re.compile(rb"\xc3(?:\x55\x8b\xec)?\x60")


def _fields(buf, base, entry, end, slots):
    """Follow both edges from a saved-register prologue up to the first
    patched operand on each path. No scanning backwards from a sentinel to
    guess a ModRM. Reject overlapping paths and interior branch targets."""
    seen, occupied, found, todo = set(), set(), set(), [entry]
    while todo:
        a = todo.pop()
        while a not in seen:
            if not entry <= a < end or len(seen) >= 512:
                return set()
            i = decode(buf, a-base, a)
            nxt = a+i.size
            if not i.mn or i.stop or nxt > end or not occupied.isdisjoint(range(a, nxt)):
                return set()
            seen.add(a)
            occupied.update(range(a, nxt))
            if nxt-4 in slots:
                operand = i.ops[1] if i.mn == "lea" else i.ops[0] if i.mn == "mov" else ()
                if (len(operand) != 6 or operand[0] != "m" or None in operand[1:3]
                        or operand[4] != 0x12345678 or buf[nxt-base-4:nxt-base] != b"\x78\x56\x34\x12"):
                    return set()
                found.add(nxt-4)
                break
            if i.mn == "ret":
                break
            if i.mn == "call":
                return set()
            if i.mn.startswith(("j", "loop")):
                if i.ops[0][0] != "j":
                    return set()
                todo.append(i.ops[0][1])
                if i.mn == "jmp":
                    break
            a = nxt
    return found


def prove(buf, base, section, addr):
    """Return (exclusive end, store addresses) or None. Never change PE flags."""
    if not PORT or not section or section.get("code") or section.get("flags", 0) & 0xe0000000 != 0xc0000000:
        return None
    lo = section["va"]
    hi = lo + min(section["rawsize"], section["vsize"])
    if not lo < addr < hi or hi-lo > 65536 or not base <= lo < hi <= base+len(buf) or buf[addr-base-1] != 0xc3:
        return None
    match = SETTER.match(buf, addr-base, hi-base)
    if not match:
        return None
    end = base + match.end()
    slots = [v for v, in struct.iter_unpack("<xI", match[1])]
    if any(not end <= a <= hi-4 for a in slots) or len({a+k for a in slots for k in range(4)}) != 4*len(slots):
        return None
    found = set()
    for m in CONSUMER.finditer(buf, match.end()-1, max(slots)-base):
        try:
            found.update(_fields(buf, base, base+m.start()+1, hi, slots))
        except (Undecodable, IndexError, struct.error):
            continue
    if found == set(slots):
        return end, slots


def rows(finder):
    """Only direct edges of proven bodies may sponsor a non-code leaf."""
    if not PORT:
        return []
    sites = {a: t for a, (_, k, t) in finder.ins.items() if k == "c" and not finder.sec(t)}
    if not sites:
        return []
    targets = {sites[a] for owner in finder.ev for a in finder.body(owner)[0] if a in sites}
    from . import cseg
    result = cseg.rows(finder, sites)
    for target in sorted(targets):
        section = next((s for s in finder.sections if s["va"] <= target < s["va"]+s["rawsize"]), None)
        proof = prove(finder.buf, finder.base, section, target)
        if proof:
            end, _ = proof
            result.append((target, end, end-target, "proven", "call+displacement-setter", "function", ""))
    return result
