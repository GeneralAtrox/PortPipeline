"""A translated function's calls to constant addresses, made by the callee's own glue (runtime/tx/tx_direct.h) in place of
tc_call's lookup, and what a wrapper says about the FPU registers at a call (fpu_whole).

The judged text is not touched. Its wrapper (tx_port.inbound_c) defines txd_ADDR, a switch over the constant targets the
text names, and has `tc_call` mean it for the length of the #include: with a constant target the switch folds to that
call, and any other target reaches tc_call through its default. The glue is txcall_NN.c's own row for the target, so what
runs is what tc_call would have found: a game.json wrapper, a native_c override, readable or translator C. A target that
gets no row links to port_tx_no_glue, which port_tx_open leaves to tc_call, as it does a target in an overlay's ranges.
Overlay units (a prefix) call as before: main's glue is not theirs.

Nearest existing: nativiser.py - its transforms rewrite the judged text and need a verdict of their own; this changes
only which host function a call enters.
"""
import re

from tx_text import COMMENT

CALL = re.compile(r"\b(?:tc_callf?|tx_call)\(\s*0x(8c[0-9a-f]{6})u\s*,")
REF = re.compile(r"\bport_tx_g_([0-9a-f]{8})\b")
FPU_STATE = re.compile(r"\bfr\d+\s*=\s*sh4_fr\((?:[0-9]|1[01])\);")  # reads fr0..fr11 from the FPU state
FPU_ANY = re.compile(r"\bsh4_(?:set_)?fr\s*\(|\bsh4_frchg\s*\(")
# Where other code may run before the body goes on: a call, a wait, a halt, or an access (a hardware register's read can
# bring a vertical blank, whose GDFS server is called on this mark: tx_rt.c port_tx_interrupt_call)
LEAVES = re.compile(r"\b(?:tc|tx|port|sq)_\w+\s*\(|\b(?:rd|wr)\w*\s*\(")


def fpu_whole(text, scratch):
    """1: the body keeps the whole FPU as state (fr4..fr11 are live there at its calls; else its locals hold them, and
    tc_call takes them from TcArgs). A body on the runtime's scratch registers (scratch) hands every register over at a
    call, also one that never names a float itself: its caller's fr4..fr11 must reach its callees, so 0 would copy TcArgs'
    over them (the same values where the body filled TcArgs in from them, at a cost; any others where not). Only one that calls nothing, reads or writes no memory and touches no float register does without."""
    code = COMMENT.sub(" ", text)
    return int(bool(FPU_STATE.search(code)) or scratch and bool(FPU_ANY.search(code) or LEAVES.search(code)))


def wrap(addr, text):
    """(lines before the judged file's #include, lines after it): [] and [] for a function with no constant target."""
    code = COMMENT.sub(" ", text)
    to = sorted(set(CALL.findall(code)))
    if not to:
        return [], []
    out = [f"void port_tx_g_{t}(const PortTcArgs *, PortTcRet *);" for t in to]
    forms = [("tc_call", "u32", f"txd_{addr}", "c.o.r0")]
    if "tc_callf(" in code:
        forms.append(("tc_callf", "f32", f"txdf_{addr}", "c.o.fr0"))
    for call, ret, name, value in forms:
        out += [f"static __forceinline {ret} {name}(u32 t, const TcArgs *args)", "{", "    PortTxCall c;",
                "    const PortTcArgs *a = (const PortTcArgs *)args;", "    switch (t) {"]
        out += [f"    case 0x{t}u: if (!port_tx_open(t, port_tx_g_{t}, a, &c)) break; port_tx_g_{t}(a, &c.o); "
                f"port_tx_close(t, a, &c); return {value};" for t in to]
        out += ["    }", f"    return {call}(t, args);", "}"]
    out += [f"#define {call}(t, args) {name}((t), (args))" for call, _, name, _ in forms]
    return out, [f"#undef {call}" for call, _, _, _ in forms]


def refs(texts):
    """The targets the wrappers {addr: text} call by glue name, sorted."""
    return sorted({t for x in texts.values() for t in REF.findall(x)})


def unglued(texts, rows):
    """txcall_index.c's lines for the targets no row defines: each links to port_tx_no_glue."""
    return [f'#pragma comment(linker, "/alternatename:_port_tx_g_{t}=_port_tx_no_glue")' for t in refs(texts) if t not in rows]
