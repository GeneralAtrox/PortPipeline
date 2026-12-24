"""What tx_port.py reads out of a judged translator file's text, and the C it writes for a value or a name: the body's
stack bound, its definitions, what its exits return, a value moved between C types, and the C name a function gets.

Nearest existing: port/tools/tx_port.py - it had these; they need no registry and no files, and it was over 400 lines.
"""
import re

DYNAMIC = 0x2000   # a frame the text cannot bound (a computed stack move, a self call): 8 KB
MARGIN = 64        # bytes past the bound, and the word an outgoing call's argument area may reach
DEF = re.compile(r"(static\s+)?\b(void|u8|s8|u16|s16|u32|s32|u64|f32)\s+(\w+)\s*\(([^()]*)\)\s*\{")
R15 = re.compile(r"\br15\s*((?:[-+*/%&|^]|<<|>>)?)=(?!=)\s*([^;,]*)")
COMMENT = re.compile(r"/\*.*?\*/", re.S)
# Registry names the guest's own library defines over guest RAM (Shinobi's syMalloc_ object replaces the SHC heap
# functions with entries on the syMalloc allocator): never the host CRT's. game.h maps each onto the kit's name
# (sdk/sy_heap.c), so readable calls, dispatch rows and any logging stub use it and the host CRT keeps its own.
GUEST_CRT = {"malloc": "sy_guest_malloc", "free": "sy_guest_free", "calloc": "sy_guest_calloc",
             "realloc": "sy_guest_realloc"}


class GlueError(Exception):
    pass


def frame_bound(text):
    """Bytes below its entry sp that a judged body can write: every `r15 -= K` (and `r15 += K` with K negative)
    summed, which covers any path through it; DYNAMIC for a computed stack move or a call of itself."""
    code = COMMENT.sub(" ", text)
    if re.search(r"\bbody\s*\(\s*r15\b", code):
        return DYNAMIC
    n = 0
    for op, rhs in R15.findall(code):
        rhs = rhs.strip()
        k = re.fullmatch(r"(0x[0-9a-f]+|\d+)u", rhs)
        if op == "" and rhs in ("sp", "0"):
            continue
        if op in ("-", "+") and k:
            v = int(k.group(1), 0)
            n += v if op == "-" else (1 << 32) - v if v & 0x80000000 else 0
        else:
            return DYNAMIC
    return min(n, DYNAMIC) + MARGIN


def definitions(text):
    """(body's (ret, parameters), the judged function's (ret, name, parameters)) of a judged file; parameters are
    [(type, name)]. The port form's body returns r0 (u32) where DP's signature returns nothing."""
    body = outer = None
    for m in DEF.finditer(COMMENT.sub(" ", text)):
        ps = [tuple(p.split()) for p in m.group(4).split(",") if p.strip() and p.strip() != "void"]
        if m.group(3) == "body":
            body = (m.group(2), [p for p in ps if not p[-1].endswith("*so_out")])  # a recursion's registers out: glue's so
        elif not m.group(1):
            outer = (m.group(2), m.group(3), ps)
    if body is None or outer is None or len(body[1]) < 2:
        raise GlueError("not the port form (no body(sp, ret_addr, ...) and judged function)")
    return (body[0], body[1][2:]), outer


def convert(value, have, want):
    """value (C type have) as the C type want: a float and a word move as bits (port_tx_u2f, port_tx_f2u)."""
    if have == want:
        return value
    if want == "f32":
        return f"port_tx_u2f((u32){value})"
    if have == "f32":
        return f"({want})port_tx_f2u({value})"
    return f"({want}){value}"


TAIL_CALL = re.compile(r"(?:r0 = tc_call|fr0 = tc_callf)\(")
INSN = re.compile(r"[0-9a-f]{8}\s+(\S+)\s*([^;]*)")


def writes_result(insn, ops, fpu):
    """Whether one disassembled instruction may write the result register (r0, or fr0 for a float)."""
    ops = [o.strip() for o in ops.split(",")] if ops.strip() else []
    if any(re.fullmatch(r"@r0\+|@-r0", o) for o in ops):
        return True
    if fpu:
        return insn == "frchg" or bool(ops) and ops[-1] in ("fr0", "dr0", "xd0", "fv0")
    return bool(ops) and ops[-1] == "r0"


def returns_fr0(text):
    """Whether every exit of a judged body returns fr0's bits in r0: what the translator writes for a function that sets
    fr0 and never r0 whose raw signature returns nothing (translate_rendering.py)."""
    m = re.search(r"static u32 body\(", text)
    exits = re.findall(r"\breturn\b[^;]*;", COMMENT.sub(" ", text[m.start():text.find("\n}", m.start())])) if m else []
    return bool(exits) and all(x in ("return f2u(fr0);", "return f2u(sh4_fr(0));") for x in exits)


def tail_return(text, fpu):
    """Whether every exit of a judged body that the translator wrote as returning nothing returns what its last call
    returned: each `return;` follows a tc_call with no branch between and no instruction after the call that writes
    the result register (the instruction comments say; the translator leaves out a write the judge never reads)."""
    m = re.search(r"static (?:void|u32) body\(", text)
    start = m.start() if m else -1
    end = text.find("\n}", start)
    if start < 0 or end < 0:
        return False
    lines = [ln.strip() for ln in text[start:end + 2].splitlines()]
    exits = [i for i, ln in enumerate(lines) if ln in ("return;", "return r0;")]
    last = len(lines) - 1
    if not exits or any(ln and ln != "}" for ln in lines[exits[-1] + 1:last]):
        return False
    for i in exits:
        j = i - 1
        while j >= 0 and not TAIL_CALL.match(lines[j]):
            ln = lines[j]
            if ln.startswith("/*"):
                for insn, ops in INSN.findall(ln[2:-2]):
                    if writes_result(insn, ops, fpu):
                        return False
            elif re.match(r"[{}]|.*[{}]\s*$|(if|while|do|for|goto|case|default)\b|\w+:", ln):
                return False
            elif re.match(r"fr0\b" if fpu else r"r0\b", ln):
                return False
            j -= 1
        if j < 0:
            return False
    return True
