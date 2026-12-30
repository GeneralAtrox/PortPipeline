"""Adapt translated SH-2 functions for the Saturn kit and write the C translation units.

Nearest existing: gen_saturn.py - these are its translation and overlay helpers, separated from game configuration.
"""
import pathlib
import re
import struct
import sys

import sp_calls

CHUNK = 120
MARGIN = 64
ENTRY_SP = re.compile(r"\br15\s*=\s*0x060fe000u;")
# the wrapper of a function that calls itself passes the entry sp to its body as a constant: the body must run at the sp
# the caller really gave it (stack-passed arguments are read at r15 + 0x54...), as every other function does
WRAP_SP = re.compile(r"\bbody\(0x060fe000u,")
PUSH = re.compile(r"\br15\s*(-=|\+=)\s*([^;]*);")
# a self-recursive function's body starts at the sp its wrapper (WRAP_SP) or its own recursive call hands it
BODY_SP = re.compile(r"\br15\s*=\s*sp;")
OTHER_R15 = re.compile(r"\br15\s*=(?!=)\s*([^;]*);")
COMMENT = re.compile(r"/\*.*?\*/", re.S)
SAFE_R15 = re.compile(r"(?:sat_entry_sp|sp|r\d+(?: [+-] (?:0x[0-9a-f]+|\d+)u)?|rd32\(r15\)|rd32\(0x[0-9a-f]+u\))")
DECL = re.compile(r"\bu32 r0\s*=\s*0(?:,[^;]*)?;")  # the statement: the translator's compact form has it on the function's first line
# a statement that writes r15 (not a comparison, not a declarator after a comma), up to its `;`
R15_WRITE = re.compile(r"(?<!,)(?<!, )(\br15\s*(?:-=|\+=|=(?!=))\s*[^;]*);")
DECL_OR_COMMENT = re.compile(r"(\bu32 r0\s*=\s*0(?:,[^;]*)?;|/\*.*?\*/)", re.S)
HELPERS = (
    "static u32 sx8(u32 a){return (u32)(s32)(s8)rd8(a);}",
    "static u32 sx16(u32 a){return (u32)(s32)(s16)rd16(a);}",
)


RETURN = re.compile(r"\breturn\s+(?!tc_call\(|tc_tail(?:_sp)?\()([^;{}]*);")
CALL = re.compile(r"(\br0\s*=\s*tc_call\([^;]*\);)")
TAIL_CALL = re.compile(r"\br0\s*=\s*tc_call\([^;]*\);\s*$")
JUMP = re.compile(r"\br0\s*=\s*tc_call\(([^;]*)\);\s*return r0;")
CALL_SP = re.compile(r"\btc_call\(([^;]*?), &a\)")  # a call from a frame whose r15 is the real sp: the callee's 9th+ stack words
# The translator's --call-sites marks (overlay.py): `/*@ret ADDR*/` after a call's target is the return address the SH-2's
# bsr/jsr put in PR. The kit hands it to the callee (sat_at before the call, sat_pr_in on entry), so the PR a function pushes
# is the real one instead of the judge's return sentinel, and the kit keeps where each open frame resumes (save states).
SITE = re.compile(r"\b(tc_call|tc_call_sp|tx_call)\(([^,;]*?)\s*/\*@ret ([0-9a-f]{8})\*/")
SITE_LEFT = re.compile(r"\s*/\*@ret [0-9a-f]{8}\*/")  # on a jump (tc_tail_sp): it keeps its own PR, as on the CPU
SENTINEL_PR = re.compile(r"\bpr\s*=\s*0x060ff000u;")
WRAP_PR = re.compile(r"\bbody\(sat_entry_sp,\s*0x060ff000u")
# a recursive function calling itself: the kit counts the levels open (sat.h sat_body_nest; a save state's safe point
# is never inside one, whose frame the kit's chain does not hold)
BODY_SELF = re.compile(r"\bbody\(r15,([^;]*)\);")
PARAM = {4: "a0", 5: "a1", 6: "a2", 7: "a3"}


def exit_regs(text, regs):
    """A callee's exit r4..r7, for code that reads one after a call (the SH-2 asm of SGL's slave command loop does:
    its handlers advance r4 over their own arguments). The judge form returns only r0, so a caller kept its own r4;
    here a function hands its r4 on at every return (a shared register, as r8..r14 already are) and its caller
    reloads it after each call. The value is what the CPU would hold, so code that ignores it is unaffected."""
    decl = DECL.search(text)
    if not decl or "static" in text:
        return text
    for n in regs:
        local = re.search(rf"\br{n}\s*=\s*0\b", decl.group(0)) is not None
        if not local and n not in PARAM:
            continue
        out = f"r{n}" if local else PARAM[n]

        def ret(m, n=n, out=out, local=local):
            # a parameter register handed on after a tail call (a fall-through chain such as SGL's shift ladders)
            # keeps what the callee left: this function's own parameter is only partly shifted
            if not local and TAIL_CALL.search(m.string[: m.start()]):
                return "return %s;" % m.group(1)
            return "{ sh4_set_r(%d, %s); return %s; }" % (n, out, m.group(1))

        text = RETURN.sub(ret, text)
        # after every call the register is what the callee left; a parameter register is its `a` variable (SGL's
        # slave handlers add to r4 after a helper has already backed it up)
        text = CALL.sub(lambda m, n=n, out=out: m.group(1) + " %s = sh4_r(%d);" % (out, n), text)
    return text


def frame_bound(text):
    """(bytes, computed): what a body can push below its entry sp: every `r15 -= K` summed (covers any path, never
    clamped - SGL loaders take 12 KB locals), or MARGIN and computed=True for a computed move, whose real sp the kit is
    told as it moves (track_sp). Plain restores (`r15 = r14`, `r15 = rd32(...)`) are the frame being unwound, not new
    room, and a recursive body's `r15 = sp` is its entry sp. There is no catch-all frame: an 8 KB one reached past a small
    task stack into what lies below it (Saturn Bomberman's sound task put its callees' frames on the CD library's work
    area there, and Battle mode never finished loading), and an interrupt taken inside such a function landed there too."""
    code = DECL.sub(" ", COMMENT.sub(" ", text))
    n = 0
    for op, rhs in PUSH.findall(code):
        k = re.fullmatch(r"(0x[0-9a-f]+|\d+)u", rhs.strip())
        if not k:
            return MARGIN, True
        v = int(k.group(1), 0)
        if op == "-=":
            n += v
        elif v & 0x80000000:
            n += (1 << 32) - v
    for rhs in OTHER_R15.findall(code):
        if not SAFE_R15.fullmatch(rhs.strip()):
            return MARGIN, True
    return n + MARGIN, False


def track_sp(text):
    """A function whose r15 moves by a computed amount (an SH-2 `sub rN,r15`: locals sized at run time) tells the kit its
    real sp after every write to r15 (sat_sp_at, port/saturn/sat_call.c), as a comma expression so `if (...) r15 = x;
    else` stays one statement. The kit then places a callee that is not handed r15, and an interrupt taken inside the
    function, below the guest's real sp, as the CPU does, where no fixed bound can be known. The declaration line and
    comments are left alone."""
    parts = DECL_OR_COMMENT.split(text)
    for i in range(0, len(parts), 2):
        parts[i] = R15_WRITE.sub(r"\1, sat_sp_at(r15);", parts[i])
    return "".join(parts)


def pass_call_sp(text):
    """Each call from a frame whose r15 is the real sp passes it (tc_call_sp), so the callee's frame starts there. A function
    that calls itself runs in `body(sp, ...)`, whose `r15 = sp` is a real entry sp too: each level's callees start below
    that level's pushes, as on the CPU (Saturn Bomberman's 06035e94, the sound task's recursive routine)."""
    if ("r15 = sat_entry_sp;" in text and "body(" not in text) or BODY_SP.search(text):
        return CALL_SP.sub(r"tc_call_sp(\1, &a, r15)", text)
    return text


def parse_guard(spec):
    """(base, bytes) of a --guard FILE@ADDR."""
    f, base = spec.rsplit("@", 1)
    return int(base, 16), pathlib.Path(f).read_bytes()


def guard_words(addr, guards):
    """The 4 words a guarded function checks (guard below), or None outside every guarded file."""
    a = addr & ~3
    for base, data in guards:
        if base <= a and a + 16 <= base + len(data):
            return struct.unpack(">4I", data[a - base:a - base + 16])
    return None


def parse_overlay(spec):
    """(tag, tx dir, (base, bytes)) of an --overlay TAG=DIR@FILE@ADDR."""
    tag, rest = spec.split("=", 1)
    if not re.fullmatch(r"[A-Za-z0-9_]+", tag):
        sys.exit(f"--overlay {spec}: the tag must be letters, digits and _")
    d, f, base = rest.rsplit("@", 2)
    return tag, pathlib.Path(d), (int(base, 16), pathlib.Path(f).read_bytes())


def tagged(text, addr, tag):
    """An overlay's function under a name of its own: fn_ADDR_TAG (and its body helper body_ADDR_TAG)."""
    return re.sub(rf"\b(fn|body)_{addr:08x}\(", lambda m: f"{m.group(1)}_{addr:08x}_{tag}(", text)


def guard(text, addr, guards, sig=None):
    """The function's text with a residency check first (--guard): its first 16 bytes as translated, compared with the
    guest's memory at each call. Unchanged outside every guarded file. sig: the name of its sat_sig_ok words (tell_apart),
    checked first (sat_resident's success clears an interpreter's pending decline, sat_interp.c)."""
    a = addr & ~3
    for base, data in guards:
        if base <= a and a + 16 <= base + len(data):
            w = struct.unpack(">4I", data[a - base:a - base + 16])
            check = (f" if ({f'!sat_sig_ok({sig}) || ' if sig else ''}!sat_resident(0x{addr:08x}u, " + ", ".join(f"0x{x:08x}u" for x in w)
                     + f")) return sat_absent(0x{addr:08x}u);")
            text = re.sub(rf"(u32 fn_{addr:08x}\([^)]*\)\s*\{{)", lambda m: m.group(1) + check, text, count=1)
            return f"extern const u32 {sig}[];\n" + text if sig else text
    return text


def word_at(base, data, a):
    """The big-endian word at a in a file loaded at base, or None outside it."""
    o = a - base
    return struct.unpack(">I", data[o:o + 4])[0] if 0 <= o and o + 4 <= len(data) else None


def tell_apart(sources):
    """Files of code loaded at the same addresses at different times (--guard and --overlay files: [(base, bytes, the
    translated function starts in it)]) can begin a function with the same 16 bytes and differ after them: Dragon Force's
    FIELD0..7.BIN all load at 06010000 and share their first 0x64 bytes, READY0..7.BIN at 002a2c60 their first 0x108, so
    the 16-byte guard ran FIELD0's translation (its literal pools, its jump tables) over FIELD3's code. For each such
    function: {(source index, start): ((addr, word), ...)}, a word of its own file per other file holding those 16 bytes,
    where that file holds another word. The word is taken from the first 16 bytes of the file's translated functions (code,
    not data the game may write); failing that, the first word of the overlap that differs. The files load whole (the game
    reads one and then calls it), so the words tell which one is in memory."""
    out, split = {}, {}

    def apart(i, j):
        if (i, j) not in split:
            base, data, starts = sources[i]
            ob, od, _ = sources[j]
            got = None
            for s in starts:
                for a in range(s & ~3, (s & ~3) + 16, 4):
                    w, v = word_at(base, data, a), word_at(ob, od, a)
                    if w is not None and v is not None and w != v:
                        got = (a, w)
                        break
                if got:
                    break
            if got is None:
                for a in range((max(base, ob) + 3) & ~3, min(base + len(data), ob + len(od)) - 3, 4):
                    w, v = word_at(base, data, a), word_at(ob, od, a)
                    if w != v:
                        got = (a, w)
                        break
            split[(i, j)] = got
        return split[(i, j)]

    for i, (base, data, starts) in enumerate(sources):
        for s in starts:
            a = s & ~3
            mine = [word_at(base, data, a + 4 * k) for k in range(4)]
            if None in mine:
                continue
            need = set()
            for j, (ob, od, _) in enumerate(sources):
                if j != i and [word_at(ob, od, a + 4 * k) for k in range(4)] == mine and apart(i, j):
                    need.add(apart(i, j))
            if need:
                out[(i, s)] = tuple(sorted(need))
    return out


def functions(tx):
    out = {}
    for p in sorted(tx.glob("*.c")):
        if re.fullmatch(r"[0-9a-f]{8}", p.stem):
            out[int(p.stem, 16)] = p
    return out


POP_PR = re.compile(r"\bpr\s*=\s*rd32\(r15\);\s*r15\s*\+=\s*4u;")
LABEL_RETURN = re.compile(r"(tc_call\([^;\n]*;(?:\s*\w+\s*=\s*sh4_r\(\d+\);)*\s*)if\s*\(pr\s*==\s*(0x[0-9a-f]+u)\)\s*goto")


def pr_returns(text):
    """A function that pops pr from its stack returns to its caller's caller, not to the label the caller set pr to
    (SGL jumps into the middle of a handler that way): mark the pop, and have the call site's label test ask."""
    text = POP_PR.sub(lambda m: m.group(0) + " sat_pr_popped();", text)
    return LABEL_RETURN.sub(lambda m: m.group(1) + "sat_window_back(r15); if (pr == " + m.group(2) + " && !sat_pr_took()) goto", text)


POP_CALL = re.compile(r"(\br0\s*=\s*(?:tc_call|tc_call_sp)\([^;]*?)\s*/\*@pop (\d+)\*/([^;]*;)")
# the translator's compact form calls through its tx_call helper: `r0 = tx_call(X /*@pop N*/, r0, ..., r15);`
POP_TX = re.compile(r"(\br0\s*=\s*tx_call\([^;]*?)\s*/\*@pop (\d+)\*/([^;]*;)")
POPS_MARK = re.compile(r"\s*/\*@pops (\d+)\*/")
POP_LEFT = re.compile(r"\s*/\*@pop \d+\*/")


def callee_pops(text, own=None, tx=False):
    """A callee that takes its caller's pushed words off the stack as it returns (sh2translate.stack_pop: Dragon Force's
    FIELD0.BIN 06050b0c ends `add #20,r15; rts`): the translator marks the call `/*@pop N*/`, and the caller's r15 goes up
    by N after it, as the CPU's does (without it the caller's later pushes, locals and saved registers were 20 bytes off:
    the strategy map was a flat teal plane, 2026-11-24). own: what the function itself takes off; it tells the kit at
    each return (sat_sp_popped), so the interpreter's r15 follows a translated callee (sat_interp.c call_out).
    tx: the same for a call through the tx_call helper (the compact form). Only overlay rows take it for now: an image
    row without it is what the live build runs (Dragon Force's FIELD 0601b2cc called 06050a14, which pops 4, through
    tx_call; its r15 stayed 4 low, so 06050988 converted the wrong double and the fixed clock's blanks moved at 4095)."""
    text = POP_CALL.sub(lambda m: f"{m.group(1)}{m.group(3)} r15 += {m.group(2)}u;", text)
    if tx:
        text = POP_TX.sub(lambda m: f"{m.group(1)}{m.group(3)} r15 += {m.group(2)}u;", text)
    text = POP_LEFT.sub("", text)
    if own:
        text = RETURN.sub(lambda m: f"return (sat_sp_popped({own}u), {m.group(1)});", text)
    return text


def call_sites(text):
    """PR on entry is the return address the caller's call handed it (sat_pr_in: the judge's sentinel 060ff000 where the
    call had no mark, so C without marks runs as before), and each marked call sets it (sat_at) just before the call."""
    text = SENTINEL_PR.sub("pr = sat_pr_in();", text)
    text = WRAP_PR.sub("body(sat_entry_sp, sat_pr_in()", text)
    text = SITE.sub(lambda m: f"{m.group(1)}(sat_at(0x{m.group(3)}u, {m.group(2)})", text)
    return SITE_LEFT.sub("", text)


def live_in(text):
    """r0..r3 reach a function as the caller held them (a function that never writes r0 hands it back, and SGL's inner
    routines read r1..r3 as inputs): the first declaration line starts them from the call's values, not 0."""
    def fix(m):
        d = re.sub(r"\b(r[0-3])\s*=\s*0\b", lambda k: "%s = sat_in_r(%s)" % (k.group(1), k.group(1)[1]), m.group(0), count=4)
        return re.sub(r"\bt\s*=\s*0\b", "t = sat_in_t()", d, count=1)
    return jump_t(DECL.sub(fix, text, count=1))


def jump_t(text):
    """T crosses a jump as on the CPU. The translator splits a function at a block a jump reaches, and that block can
    start with a bt/bf on the jumper's T (Dragon Force's 06014464 began `while (!t)` from t = 0: the load menu's row loop
    never ended). A function that keeps T hands it to the function it jumps to (sat_set_t before tc_tail_sp), and a
    function starts from the T a jump handed it (sat_in_t; 0 after a call, as before)."""
    if not re.search(r"\bt = sat_in_t\(\)", text):
        return text
    return re.sub(r"\breturn tc_tail_sp\(", "return sat_set_t(t), tc_tail_sp(", text)


WAIT_READ = r"(rd8\(sh4_stc_gbr\(\) \+ %du\);\s*t = [^;]+;)(\s*\} while \(t\);)"


def vblank_waits(text, offsets):
    """A loop on a byte only the vertical-blank handler sets (game.json "vblank_flags", offsets from GBR) tells the machine it waits."""
    for o in offsets:
        text = re.sub(WAIT_READ % o, lambda m: m.group(1) + " if (t) sat_vblank_wait();" + m.group(2), text)
    return text


OVL_STACK_READ = re.compile(r"\b(a\.s\[\d\]|arg_s\d)\s*=\s*rd32\(")
HELPER_READ = re.compile(r"\bb\.s\[i\]\s*=\s*rd32\(")
HELPER_CALL = re.compile(r"\breturn\s+tc_call\(target,\s*&b\);")
OVL_CALL = re.compile(r"\btc_call\(([^;]*?),\s*&(a|b)\)")  # either form: `tc_call(X, &a)` or the compact `tc_call(X,&a)`


def ovl_calls(text):
    """An overlay row's calls and jumps go through the kit's sat_ovl_call / sat_ovl_tail (port/saturn/sat.h): its code ran
    in the interpreter before, whose call out reads the 8 stack words at r15 on the bus and is a call only to a function
    translated in that build; to anything else (another overlay function) the interpreter carried on in place, so the call
    is quiet (no call count, save point or hooks) and the stack words are read here without side effects (sat_peek32).
    A plain tc_call left passes r15 when it is the frame's real sp (pass_call_sp's rule; the translator's compact form,
    `tc_call(X,&a)`, escapes CALL_SP, so it is matched here without the space: Dragon Force's READY0 002d8622 counted 10
    calls a blank that the live build's interpreter made in place, and the fixed clock's blanks moved), else sp 0: the kit
    places the frame, the words at sat_entry_sp. The tx_call helper's call is the same call (its r15 parameter). No
    tc_call, tc_call_sp or tc_tail_sp is left in an overlay row."""
    text = OVL_STACK_READ.sub(r"\1 = sat_peek32(", text)
    text = HELPER_READ.sub("b.s[i] = sat_peek32(", text)
    text = HELPER_CALL.sub("return sat_ovl_call(target, &b, r15);", text)
    text = re.sub(r"\btc_call_sp\(", "sat_ovl_call(", text)
    text = re.sub(r"\btc_tail_sp\(", "sat_ovl_tail(", text)
    sp = "r15" if ("r15 = sat_entry_sp;" in text and "body(" not in text) or BODY_SP.search(text) else "0u"
    text = OVL_CALL.sub(lambda m: f"sat_ovl_call({m.group(1)}, &{m.group(2)}, {sp})", text)
    left = re.search(r"\btc_(?:call|call_sp|tail|tail_sp)\s*\(", text)
    if left:
        raise ValueError(f"gen_saturn: an overlay row keeps a kit call ovl_calls did not route: {text[left.start():left.start() + 80]}")
    return text


# the translator's `static u32 tx_call(...)` helper (an overlay function that calls through it carries its own copy; two of
# them in one chunk clashed, C2084): one copy heads the unit
TX_CALL_DEF = re.compile(r"(?:/\*\s*A call:.*?\*/\s*)?static u32 tx_call\([^)]*\)\s*\{.*?return [^;]*;\s*\}", re.S)


# TcArgs is the SH-4's too: its 8 float registers are left out of a Saturn port (tc_rt.h TC_ARGS_NO_FR)
ARGS_INIT = re.compile(r"(\bTcArgs a\s*=\s*\{\{0(?:,\s*0){3}\}),\s*\{0(?:,\s*0){7}\}(?=,\s*\{0(?:,\s*0){7}\})")
ARGS_FLOAT = re.compile(r"\b[ab]\.fr\[i\]\s*=\s*0\.0f;")


def integer_args(text):
    return ARGS_FLOAT.sub("", ARGS_INIT.sub(r"\1", text))


def unit(out, name, texts):
    defs, texts = [], [integer_args(t) for t in texts]

    def take(m):
        defs.append(m.group(0))
        return ""
    texts = [TX_CALL_DEF.sub(take, t) for t in texts]
    head = '#include "tc_rt.h"\n#include "sat.h"\n' + "\n".join(HELPERS) + "\n" + "".join(d + "\n" for d in sp_calls.helpers(defs, texts))
    (out / name).write_text(head + "\n".join(texts), encoding="utf-8")


def write_extra(out, texts):
    """Functions the catalogue missed (--extra): one unit built beside the kit, so adding one does not rebuild the chunks."""
    unit(out, "txextra.c", texts)


def write_chunk(out, idx, texts):
    unit(out, f"txchunk_{idx:02d}.c", texts)
