"""Data embedded in executable PE sections, named only by immediate operands."""
import re


ASCII = re.compile(rb"[\t\r\n\x20-\x7e]{1,2048}\0")
WIDE = re.compile(rb"(?:[\t\r\n\x20-\x7e]\0){1,2048}\0\0")
# MSVC loads a GUID address into EDI between setting ECX to four and
# comparing the 16 bytes with REPE CMPSD. Permit the intervening ESI load
# and zeroing of a result register, neither of which can change ECX or EDI.
COMPARE = re.compile(rb"\x6a\x04\x59\xbf....(?:\x8b\x75.|\x8b\xf0)?(?:\x33[\xc0\xd2\xdb])?\xf3\xa7", re.S)


def _literal(buf, start, end):
    # Either representation can start with a single printable byte.
    for pattern in (WIDE, ASCII):
        match = pattern.match(buf, start, end)
        if match:
            return match.end()
    return start


def _strings(buf, lo, o, end):
    """Recognize adjacent narrow/wide NUL strings with zero alignment padding."""
    p = _literal(buf, o, end)
    if p == o:
        return False
    count = 1
    for _ in range(3):
        q = p
        for nxt in (p, (p+3) & ~3, (p+7) & ~7):
            if any(buf[p:nxt]):
                break
            candidate = _literal(buf, nxt, end)
            if candidate > nxt:
                q = candidate
                break
        if q == p:
            break
        count += 1
        p = q
    # Include an immediately preceding complete string for a final element.
    left = o
    for start in range(max(lo, o-128), o, 4):
        if start > lo and buf[start-1]:
            continue
        prev = _literal(buf, start, o)
        if prev > start and o-prev <= 7 and not any(buf[prev:o]):
            left = start
            count += 1
            break
    return (count >= 2 and p-left >= 16) or (count >= 3 and p-left >= 12)


def object_kind(f, a):
    """Called for aligned pointer/immediate roots. The caller checks independent flow."""
    o, end = a - f.base, f.sec(a)[1] - f.base
    if o+12 <= end and all(p in f.relocs and f.sec(f.t.u32(p)) for p in (a, a+4, a+8)):
        return "relocated code pointer array"
    if (o+24 <= end and f.t.u32(a+8) == 0
            and all(a+k in f.relocs and f.sec(f.t.u32(a+k)) for k in (0, 4, 12, 16, 20))):
        return "relocated code pointer arrays separated by NULL"
    if a in f.relocs:
        return None
    if _strings(f.buf, f.sec(a)[0]-f.base, o, end):
        return "inline string list"
    # Consecutive little-endian version 4 UUIDs with RFC variant bits.
    if o+48 <= end and all(f.buf[k+7] >> 4 == 4 and f.buf[k+8] >> 6 == 2 for k in range(o, o+48, 16)):
        if o+96 <= end and all(f.buf[k+7] >> 4 == 4 and f.buf[k+8] >> 6 == 2 for k in range(o+48, o+96, 16)):
            return "six consecutive version 4 GUIDs"
        for site in f.imms[a]:
            p = site - f.base
            if p >= 3 and site+1 in f.relocs and f.t.u32(site+1) == a and COMPARE.match(f.buf, p-3):
                return "GUID array compared as four DWORDs"


def string_cells(f, words):
    """Three relocated data pointers name consecutive NUL-terminated
    strings. A non-relocated aligned word spanning their boundary is not
    evidence for a code pointer. Preserve all independent references."""
    if not f.relocs:
        return
    for cell in f.relocs:
        if cell+4 not in f.relocs or cell-4 not in f.relocs or not f.t.span(cell-4, 12):
            continue
        a = f.t.u32(cell)
        p = a-1
        if p not in words or p in f.relocs or f.t.u32(cell+4) != a+3:
            continue
        prev = f.t.u32(cell-4)
        if (prev < p and f.t.string(prev) and f.t.string(a) and f.t.string(a+3)
                and f.buf.find(b"\0", prev-f.base) == p-f.base
                and f.buf.find(b"\0", a-f.base) == a+2-f.base):
            yield p
