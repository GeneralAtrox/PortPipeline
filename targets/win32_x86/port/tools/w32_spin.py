"""Prove short, store-free polling loops before fast lowering.
Nearest existing: x64/spin.py uses iced operands unavailable in the PE32 lift.
"""
import re

from w32_flow import GPR, WRITTEN

READ = re.compile(r"\b(?:%s)\b" % "|".join(GPR))


def spins(steps, instructions):
    """Only straight-line loops. Reject stores, helper calls, and registers
    carrying progress across iterations. PAUSE is explicit intent to wait."""
    labels = {label: i for i, s in enumerate(steps) for label in s.labels}
    result = set()
    for i, edge in enumerate(steps):
        if len(edge.gotos) != 1 or "XB_TICK();" not in edge.text:
            continue
        start = labels[edge.gotos[0]]
        if not 0 <= i-start < 64 or not edge.mn.startswith("j"):
            continue
        pause = polling = False
        written, incoming = set(), set()
        for s in steps[start:i]:
            if s.mn.startswith("j") and not s.ends and len(s.gotos) == 1 and labels[s.gotos[0]] > i:
                continue  # forward exit cannot carry work to the next iteration
            if s.mn not in ("mov", "movzx", "movsx", "cmp", "test", "nop", "pause", "and", "or", "xor"):
                break
            if re.search(r"\b(?:wr\d+|xb_(?!par\b)\w+|XB_\w+)\(", s.text) or s.flow:
                break
            pause |= instructions.get(s.addr) == b"\xf3\x90"
            polling |= bool(re.search(r"\brd\d+\(", s.text))
            # Ignore plain assignment destinations, retain read-modify-writes.
            rhs = re.sub(r"\b\w+ = ", "", s.text)
            incoming.update(set(READ.findall(rhs)) - written)
            written.update(WRITTEN.findall(s.text))
        else:
            if pause or (polling and not incoming & written):
                result.add(edge.at)
    return result
