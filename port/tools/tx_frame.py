"""Two build passes over translator C, both off unless game.json "native" lists them ("frame_locals", "ram_direct"):

frame_locals: a register the SH-4 code spills to its own stack frame and reads back is read from a C local instead of guest
RAM. The store stays a guest store (`wr32(r15 + 4u, fs_8 = r5)`), so RAM holds what it held before at every call, save
state, poll and stack scan; only the read back goes (`TCX_SLOT(fs_8, r15 + 4u)`), and only where that store, or one just
like it, is the last write of the word on every path (tx_flow.solve). A whole function is left alone when its frame can be
written any other way than by its own `r15 + constant`: r15 copied, added to a register or passed on, `sp` used again, a
setjmp in it, a stack move that is not a constant, a depth that differs between two paths, or a frame past what the glue
reserves (tx_text.DYNAMIC). A store through `r15 + register` ends every slot; a byte or half store ends the word it hits.
So does a store whose address can come from a constant in the 64 KB at 0x8c000000 (or its 0x0c and 0xac views), the RAM
below the game image that holds the boot stack (_Low): a start-up routine fills it by address, its own frame included
(Lodoss EU, 2026-12-26).
Kept across calls: a callee's frame starts below this one's and its stack arguments are a copy (tx_rt.c port_tx_enter),
so with the address never taken only a pointer from outside the body could write the slot: one the game kept from an
earlier frame at the same place, or a low address read from memory or passed in. DP_TX_FRAME=check builds every such read
as one that compares the local with RAM and reports a difference (tx_spin.c port_tx_slot_bad): the replay to run before a
game turns this on.

ram_direct: a read or write whose address is known to be RAM goes without the tests for a spin word, the store queues and
absent areas (tc_rt_inline.h rd32_ram, volatile like the full ones). Known: this frame at a known depth, and 32-bit reads
of a constant in the 16 MB at 0x8c000000, written there or in a register on every path to it. The stores and the narrow
reads of a constant are left: the compiler folds their tests already. A spin word the game names (game.json spin_words,
or port_spin_word in its sources) keeps the full read; one named by a computed address turns ram_direct off, and one the
build did not see stops the game when it is named (tx_ram_direct.h, tx_spin.c).

DP_TX_FRAME overrides game.json for one build: 0 (off), 1 (both), check (both, reads compared).
The judged files are never edited: a changed function's wrapper includes a copy in OUT/tx_frame. It runs last, on functions
the nativiser did not take; it adds locals and nothing at the top level, so a shard still holds the function.

Nearest existing: nativiser.py - its transforms are judged function by function on whole compiled copies and its file is
at 400 lines; these need no judge run, only the flow of one body, and apply to the 90% of functions it does not take.
"""
import os
import pathlib
import re

import gen_gate
import tx_flow
from tx_sqfast import INCLUDE
from tx_text import COMMENT, DYNAMIC

NAMES = ("frame_locals", "ram_direct")
ENV = "DP_TX_FRAME"
NUM = r"(0x[0-9a-fA-F]+|\d+)u?"
AT = r"\(?\s*r15\s*(?:\+\s*" + NUM + r")?\s*\)?"
LOAD = re.compile(r"\brd(8|16|32|f32)\(\s*(" + AT + r")\s*\)")
STORE = re.compile(r"wr(8|16|32|f32)\(\s*(" + AT + r")\s*,")
INDEXED = r"\(?\s*(?:r\d+\s*\+\s*r15|r15\s*\+\s*r\d+)\s*\)?"
INDEXED_LOAD = re.compile(r"\brd(?:8|16|32|f32)\(\s*" + INDEXED + r"\s*\)")
INDEXED_STORE = re.compile(r"wr(?:8|16|32|f32)\(\s*" + INDEXED + r"\s*,")
SIGNED = re.compile(r"\bsx(?:8|16)\(\s*" + AT + r"\s*\)")
MOVE = re.compile(r"r15\s*([-+])=\s*" + NUM + r"\s*")
DECLARED = re.compile(r"u32\b[^()]*\br15\s*=\s*0u?\b[^()]*")
PASSED = re.compile(r"\btx_call\((.*),\s*r15\s*\)")
R15, SP = re.compile(r"\br15\b"), re.compile(r"\bsp\b")
SETS = re.compile(r"\b(r\d+)\s*(?:(?:[-+*/%&|^]|<<|>>)?=(?!=)|\+\+|--)|(?:\+\+|--|&)\s*(r\d+)\b")
CONSTANT = re.compile(r"(r\d+)\s*=\s*" + NUM + r"\s*")
READ = re.compile(r"\brd(f?32)\(\s*(?:(r\d+)\s*(?:\+\s*" + NUM + r")?|" + NUM + r")\s*\)")
SIZE = {"8": 1, "16": 2, "32": 4, "f32": 4}
RAM_LO, RAM_HI = 0x8c000000, 0x8d000000
AREA = 0x1fffffff
LOW_VIEWS = (0x0c00, 0x8c00, 0xac00)  # high halves of the 64 KB below the game image (guest_mem.c's three RAM views)
HEX = re.compile(r"\b0x[0-9a-fA-F]+")
NAME = re.compile(r"\b[A-Za-z_]\w*")
ASSIGN = re.compile(r"\b([A-Za-z_]\w*)\s*(?:(?:[-+*/%&|^]|<<|>>)?=(?!=)|\+\+|--)|(?:\+\+|--)\s*([A-Za-z_]\w*)")
CALL = re.compile(r"\b(?!(?:if|while|for|switch|return)\b)[A-Za-z_]\w*\s*\(")
ANY_STORE = re.compile(r"\b(sq_)?wr(?:8|16|32|f32)\(")
BAD = "two depths"
REACH = 0x1000  # bytes above the entry sp a frame access may still be taken as stack (its caller's argument words)


class Leave(Exception):
    """The function is left as it is, and why."""


def _num(s):
    return int(s, 0) if s else 0


def _helper_reads_only(code):
    """Whether the file's own tx_call helper only reads its stack parameter (the last one)."""
    m = re.search(r"\bstatic\s+(?:\w+\s+)*u32\s+tx_call\(([^()]*)\)\s*\{", code)
    if not m:
        return False
    sp, depth, i = m.group(1).split(",")[-1].split()[-1], 1, m.end()
    while depth and i < len(code):
        depth += (code[i] == "{") - (code[i] == "}")
        i += 1
    rest = re.sub(r"\brd32\(\s*" + sp + r"\s*(?:\+\s*" + NUM + r")?\s*\)|\(void\)\s*" + sp + r"\b", " ", code[m.end():i])
    return not re.search(rf"\b{re.escape(sp)}\b", rest)


def _closing(t, i):
    """The index past the bracket that closes the one opened just before i."""
    depth = 1
    while depth and i < len(t):
        depth += (t[i] == "(") - (t[i] == ")")
        i += 1
    return i


def _parts(t):
    """t cut at the commas outside its brackets."""
    out, depth, start = [], 0, 0
    for i, c in enumerate(t):
        depth += (c == "(") - (c == ")")
        if c == "," and not depth:
            out.append(t[start:i])
            start = i + 1
    return [*out, t[start:]]


class _Low:
    """Which values of a body can come from a constant address in the RAM below the game image, however its paths run: a
    variable set from such a constant or from another such variable, and the stack frame (one name for all its words) once
    one is spilled there. What a call returns or memory holds is not followed."""

    def __init__(self, code, nodes):
        self.names = set()
        if not self.constant(code):
            return
        sets = []
        for n in nodes:
            t = code[n.start:n.end]
            if m := STORE.match(t) or INDEXED_STORE.match(t):
                t = "FRAME = " + t[m.end():]
            for t in _parts(self.frame_reads(t)):  # `u32 r0 = 0, r1 = 0`: each its own value
                plain = self.without_calls(t)
                for m in ASSIGN.finditer(t):  # one inside a call's arguments: the whole part counts as its value
                    var = m.group(1) or m.group(2)
                    sets.append((var, plain if any(var in g.groups() for g in ASSIGN.finditer(plain)) else t))
        more = True
        while more:
            more = {v for v, value in sets if v not in self.names and self.holds(value)}
            self.names |= more

    @staticmethod
    def constant(t):
        return any(int(m.group(0), 16) >> 16 in LOW_VIEWS for m in HEX.finditer(t))

    @staticmethod
    def frame_reads(t):
        return INDEXED_LOAD.sub(" FRAME ", LOAD.sub(" FRAME ", t))

    @staticmethod
    def without_calls(t):
        while m := CALL.search(t):
            t = t[:m.start()] + " 0 " + t[_closing(t, m.end()):]
        return t

    def holds(self, t):
        return self.constant(t) or not self.names.isdisjoint(NAME.findall(t))

    def stored_through(self, t):
        """Whether a statement stores through such an address (the first argument; a store queue helper's second)."""
        for m in ANY_STORE.finditer(t) if self.names or self.constant(t) else ():
            args = _parts(t[m.end():_closing(t, m.end()) - 1])
            if self.holds(self.without_calls(self.frame_reads(args[1 if m.group(1) else 0]))):
                return True
        return False


class Body:
    """One judged text's body: its nodes, and for each what it does to the frame and to registers holding a constant."""

    def __init__(self, text, frame, ram):
        self.text = text
        self.code = code = COMMENT.sub(lambda m: re.sub(r"[^\n]", " ", m.group(0)), text)
        span = tx_flow.body_span(code)
        if not span:
            raise Leave("no body")
        self.start, end = span
        self.why = None  # why the frame's locals are off, with ram_direct still possible
        try:
            self.nodes = tx_flow.graph(code, *span)
        except tx_flow.Unknown as e:
            raise Leave(f"flow: {e}") from None
        self.low = _Low(code[self.start:end], [tx_flow.Node(n.start - self.start, n.end - self.start) for n in self.nodes])
        self.ops = [self.op(n) for n in self.nodes]
        self.frame = frame and not self.why
        self.ram = ram
        if "setjmp" in code[self.start:end]:
            self.off("setjmp")
        self.before = tx_flow.solve(self.nodes, (None, frozenset(), frozenset()), self.step, self.meet)
        if any(s and s[0] == BAD for s in self.before):
            self.off(BAD)
        deep = min((s[0] for s in self.before if s and isinstance(s[0], int)), default=0)
        if -deep > DYNAMIC - 0x100:
            self.off("frame past the glue's reserve")

    def off(self, why):
        self.why, self.frame = self.why or why, False

    def op(self, n):
        """(kind, a, b, registers set, constant set) of a node; kind: None, "entry", "move", "store", "wild"."""
        t = self.code[n.start:n.end]
        sets = [g for m in SETS.finditer(t) for g in m.groups() if g]
        const = CONSTANT.fullmatch(t)
        const = (const.group(1), _num(const.group(2))) if const and const.group(1) != "r15" else None
        once = len(sets) == 1 and re.match(rf"{sets[0]}\b", t)  # `r3 = rd32(r3 + 4u)`: read before it is set
        kind = a = b = None
        if R15.search(t) or SP.search(t):
            kind, a, b = self.stack_op(t)
        if kind is None and self.low.stored_through(t):
            kind = "wild"
        return kind, a, b, frozenset(sets), const, once

    def stack_op(self, t):
        if re.fullmatch(r"r15\s*=\s*sp\s*", t):
            return "entry", None, None
        if m := MOVE.fullmatch(t):
            k = _num(m.group(2))
            k -= (k & 0x80000000) << 1
            return "move", k if m.group(1) == "+" else -k, None
        if DECLARED.fullmatch(t) or re.fullmatch(r"\(void\)\s*(?:r15|sp)\s*", t):
            return None, None, None
        kind = a = b = None
        rest = t
        for r, k in ((STORE, "store"), (INDEXED_STORE, "wild")):
            if m := r.match(t):
                i = _closing(t, m.end())
                if t[i - 1] != ")" or t[i:].strip():
                    break
                kind, rest = k, t[m.end():]
                a, b = (m.group(1), _num(m.group(3))) if k == "store" else (None, None)
                break
        for r in (LOAD, INDEXED_LOAD, SIGNED):
            rest = r.sub(" ", rest)
        if (m := PASSED.search(rest)) and _helper_reads_only(self.code):
            rest = rest[:m.start()] + m.group(1) + rest[m.end():]
        if R15.search(rest) or SP.search(rest):
            self.why = self.why or "r15 is copied, passed on or stored through"
            return "lost", None, None
        return kind, a, b

    @staticmethod
    def meet(a, b):
        return a[0] if a[0] == b[0] else BAD, a[1] & b[1], a[2] & b[2]

    def step(self, i, state):
        at, slots, consts = state
        kind, a, b, sets, const, _ = self.ops[i]
        if kind == "entry":
            at, slots = 0, frozenset()
        elif kind == "move":
            at = at + a if isinstance(at, int) else at
            slots = frozenset(s for s in slots if isinstance(at, int) and s[0] >= at)
        elif kind in ("wild", "lost") or (kind == "store" and not isinstance(at, int)):
            slots = frozenset()
        elif kind == "store":
            lo, n = at + b, SIZE[a]
            slots = frozenset(s for s in slots if s[0] + 4 <= lo or s[0] >= lo + n)
            if n == 4 and at <= lo < 0 and lo + 4 <= 0 and not lo & 3:
                slots |= {(lo, a)}
        if kind == "lost" and "r15" in sets:
            at = BAD
        if sets:
            consts = frozenset(c for c in consts if c[0] not in sets)
        if const:
            consts |= {const}
        return at, slots, consts

    def rewrite(self, spins, check):
        """(the new text or None, reads from locals, accesses made direct)."""
        loads, direct, stores = [], [], []
        for n, op, state in zip(self.nodes, self.ops, self.before):
            if state is None:
                continue
            at, slots, consts = state
            t, base = self.code[n.start:n.end], n.start
            known = isinstance(at, int)
            for m in LOAD.finditer(t):
                lo = at + _num(m.group(3)) if known else 0
                if self.frame and known and (lo, m.group(1)) in slots:
                    loads.append((base + m.start(), base + m.end(), (lo, m.group(1)), m.group(2)))
                elif self.ram and known and -DYNAMIC <= lo < REACH:
                    direct.append((base + m.start(), f"rd{m.group(1)}"))
            if op[0] == "store" and known and -DYNAMIC <= at + op[2] < REACH:
                m = STORE.match(t)
                stores.append((base, base + m.end(), n.end, (at + op[2], op[1])))
            if self.ram:
                held = dict(consts) if not op[3] or op[5] else {r: v for r, v in consts if r not in op[3]}
                for m in READ.finditer(t):
                    if m.group(2) and m.group(2) not in held:
                        continue
                    addr = held[m.group(2)] + _num(m.group(3)) if m.group(2) else _num(m.group(4))
                    if RAM_LO <= addr < RAM_HI and not addr & 3 and addr & AREA not in spins:
                        direct.append((base + m.start(), f"rd{m.group(1)}"))
        want = {s for _, _, s, _ in loads}
        edits = [(a, b, f"TCX_SLOT{'_CHECK' if check else ''}{'F' if s[1] == 'f32' else ''}({name(s)}, {at.strip()})")
                 for a, b, s, at in loads]
        edits += [(a, a + len(fn), fn + "_ram") for a, fn in direct]
        for a, b, end, s in stores:
            if self.ram:
                edits.append((a, a + len(f"wr{s[1]}"), f"wr{s[1]}_ram"))
            if s in want:
                edits.append((b, b, f" {name(s)} ="))
        if not edits:
            return None, 0, 0
        if want:
            words, floats = (sorted(name(s) for s in want if s[1] == t) for t in ("32", "f32"))
            line = "".join(f"\n    {ty} {', '.join(f'{x} = {z}' for x in xs)};"
                           for ty, xs, z in (("u32", words, "0"), ("f32", floats, "0.0f")) if xs)
            edits.append((self.start, self.start, line))
        text = self.text
        for a, b, new in sorted(edits, reverse=True):
            text = text[:a] + new + text[b:]
        return text, len(loads), len(direct) + (len(stores) if self.ram else 0)


def name(slot):
    """A slot's local: its distance below the entry sp, by the type of the store that fills it."""
    return f"{'ff' if slot[1] == 'f32' else 'fs'}_{-slot[0]:x}"


def transform(text, frame=True, ram=True, spins=(), check=False):
    """(the rewritten text or None, reads from locals, direct accesses, why the frame's locals are off or None)."""
    try:
        body = Body(text, frame, ram)
    except Leave as e:
        return None, 0, 0, str(e)
    new, loads, direct = body.rewrite({s & AREA for s in spins}, check)
    return new, loads, direct, body.why


def spin_words(cfg):
    """The spin words this game names: a set of addresses, or None when its sources compute one."""
    words = set(cfg.get("spin_words") or ())
    for src in [*(cfg.get("sources") or ()), *(cfg.get("sdk") or ())]:
        p = pathlib.Path(str(src))
        if not p.is_file():
            continue
        code = COMMENT.sub(" ", p.read_text(encoding="utf-8", errors="replace"))
        for m in re.finditer(r"\bport_spin_word\s*\(\s*([^;]*?)\s*\)\s*;", code):
            macro = re.findall(rf"(?m)^[ \t]*#[ \t]*define[ \t]+{re.escape(m.group(1))}[ \t]+(\S+)", code)
            k = re.fullmatch(NUM, (macro[0] if len(macro) == 1 else m.group(1)).replace("U", "u"))
            if not k:
                return None
            words.add(_num(k.group(1)))
    return {int(w, 16) if isinstance(w, str) else w for w in words}


def chosen(cfg):
    """(frame_locals, ram_direct, check) for this build."""
    env = os.environ.get(ENV, "")
    if env not in ("", "0", "1", "check"):
        raise SystemExit(f"{ENV}: 0, 1 or check")
    on = cfg.get("native") or ()
    return (env != "0", env != "0", env == "check") if env else (NAMES[0] in on, NAMES[1] in on, False)


def apply(cfg, tx_texts, out, write_if_changed):
    """Points each changed function's wrapper in {addr: text} at its copy in OUT/tx_frame, but for the nativiser's frozen
    copies (OUT/native), and prints the counts."""
    frame, ram, check = chosen(cfg)
    header = pathlib.Path(out) / "include" / "tx_ram_direct.h"
    spins = spin_words(cfg) if ram else set()
    if spins is None:
        print("ram_direct: off, a source of the game names a spin word by a computed address")
        ram, spins = False, set()
    words = ", ".join(f"0x{w & AREA:08x}u" for w in sorted(spins)) or "0u"
    header.parent.mkdir(parents=True, exist_ok=True)  # always there: tx_spin.c is built again when it changes
    write_if_changed(header, "/* Generated by port/tools/tx_frame.py: the spin words ram_direct knew of (tx_spin.c). */\n"
                     + (f"#define PORT_TX_RAM_DIRECT {words}\n" if ram else ""))
    if not (frame or ram):
        return
    native = (pathlib.Path(out) / "native").as_posix() + "/"
    keep = gen_gate.keep(out, "tx_frame", [frame, ram, check, sorted(spins)])
    nfn = loads = direct = 0
    left = {}
    for addr, wrapper in sorted(tx_texts.items()):
        m = INCLUDE.search(wrapper)
        if not m or m.group(1).startswith(native):
            continue
        src, copy = pathlib.Path(m.group(1)), pathlib.Path(out) / "tx_frame" / f"{addr}.c"

        def make(src=src):
            new, a, b, why = transform(src.read_text(encoding="utf-8", errors="replace"), frame, ram, spins, check)
            return new, [a, b, why]
        if keep:
            wrote, (a, b, why) = keep.run(addr, src, copy, make, write_if_changed)
        else:
            new, (a, b, why) = make()
            wrote = new is not None
            if wrote:
                copy.parent.mkdir(parents=True, exist_ok=True)
                write_if_changed(copy, new)
        if frame and why:
            left[why] = left.get(why, 0) + 1
        if wrote:
            tx_texts[addr] = wrapper[:m.start(1)] + copy.as_posix() + wrapper[m.end(1):]
            nfn, loads, direct = nfn + 1, loads + a, direct + b
    print(f"tx_frame{' (check)' if check else ''}: {nfn} translated functions, {loads} stack reads from locals, {direct} direct "
          f"RAM accesses; frames left: " + (", ".join(f"{n} {w}" for w, n in sorted(left.items())) or "none"))
