"""Backward liveness for the translator's thread-local vector file.

Nearest existing: xb_nativise_vmx.vector_carry proves whole calls clean.
Here each bit represents one slot, including the non-ABI registers. The low
half of a summary is live-in with no live outputs, the high half with all
outputs observable. These two evaluations describe every possible caller
because a TLS load observes one slot and a store replaces one entire slot.
"""
from collections import defaultdict
from pathlib import Path
import re

import xb_nativise_vmx as vmx

ALL = (1 << 128) - 1
EXIT = ALL << 128
UNKNOWN = EXIT | ALL
ENTRY = re.compile(r"\bfn_[a-f0-9]{8}\([^;{}]*\)\s*\{")
TOKEN = re.compile(r"\s*(?:(\w+)\s*:(?!:)|([^;{}]*)([;{}]))")
CALL = re.compile(r"(?:(?:\w+\s*=|\(void\))\s*)?tc_callf?\(0x([0-9a-f]{8})u,\s*&a\)")
NV = re.compile(r"(?:(?:\w+\s*=|\(void\))\s*)?xb_tc_callf?_slot_nv\(\d+u,\s*&a\)")
LOAD = re.compile(rf"\bxv_ldv\(({vmx.NUMBER})u\)")
SELF_COPY = re.compile(rf"xv_stv\(({vmx.NUMBER})u,\s*xv_ldv\(({vmx.NUMBER})u\)\)")
HAZARD = re.compile(r"\btc_vr\b|setjmp|longjmp|\bxb_eh_|#|//|/\*|['\"]")
CONTROL = re.compile(r"\b(?:return|break|continue|goto|switch|case|default|while|do|for|else|if)\b")
OBSERVE = re.compile(r"\b(?:tc_call\w*|xb_\w*|fn_\w*|xg_\w*|xv_stv|xv_ldv)\s*\(")
OTHER_CALL = re.compile(r"\b(?!(?:if|while|for|switch|return|sizeof|tc_\w+|xv_\w+|px_\w+|ppc_\w+|"
                        r"(?:rd|wr)(?:8|16|32|64|f32|f64)[rd]?)\s*\()\w+\s*\(")


def safe_slots(slots):
    """The runtime can substitute a different body even for a known dispatch slot."""
    switch = (Path(__file__).resolve().parents[1] / "runtime/xb_guest_switch.h").read_text()
    overridden = {int(pc, 16) for pc in re.findall(r"\btarget\s*==\s*(0x\w{8})u", switch)}
    return set(slots) - overridden


def graph(text):
    """Only retain statements affecting control flow or the vector file.
    Unknown compound statements fence both edges (including loops and switches).
    The small grammar is for emit.py / emit.compact, never arbitrary C.
    """
    entry = ENTRY.search(text)
    if not entry:
        return None
    start = entry.end()
    try:
        end = vmx.closing(text, start) - 1
    except IndexError:
        return None
    if HAZARD.search(text, start, end):
        return None
    for name, (lo, hi) in vmx.definitions(text[:start]).items():
        if name in ("xv_stv", "xv_ldv") and vmx.squeeze(text[lo:hi]) != vmx.canonical(name):
            return None
    # Keep offsets into the input. A zero initializer isn't a control-flow block.
    body = re.sub(r"=\s*\{\s*0\s*\}", lambda m: " " * len(m[0]), text[start:end])
    nodes, blocks, labels, jumps = [], [], {}, []
    pos = 0
    while pos < len(body):
        match = TOKEN.match(body, pos)
        if not match:
            if body[pos:].strip():
                return None
            break
        pos = match.end()
        label, raw, delim = match.groups()
        i = len(nodes)
        if label:
            labels[label] = i
            continue
        s = raw.strip()
        if delim == "{":
            if re.fullmatch(r"if\s*\(.*\)", s, re.S) and not OBSERVE.search(s) and not OTHER_CALL.search(s):
                blocks.append(i)
                nodes.append(["branch", 0, None])
            elif s == "else" and nodes and nodes[-1][0] == "join":
                head = nodes[-1][1]
                nodes[head][1] = i
                nodes[-1] = ["jump", 0, None]
                blocks.append(i - 1)
            else:
                blocks.append(None)
                nodes.append(["opaque", 0, None])
            continue
        if delim == "}":
            if s or not blocks:
                return None
            head = blocks.pop()
            if head is None:
                nodes.append(["opaque", 0, None])
            elif nodes[head][0] == "branch":
                nodes[head][1] = i + 1
                nodes.append(["join", head, None])
            else:
                nodes[head][1] = i
            continue
        if m := vmx.OWN_STORE.fullmatch(s + ";"):
            k = int(m[1], 0)
            if k >= 128:
                return None
            nodes.append(["store", 1 << k, (start + match.start(2), start + pos)])
        elif (m := SELF_COPY.fullmatch(s)) and int(m[1], 0) == int(m[2], 0) < 128:
            # The translator sometimes folds a reload straight into the
            # next spill. The nonvolatile TLS slot is unchanged.
            nodes.append(["identity", 0, (start + match.start(2), start + pos)])
        elif m := CALL.fullmatch(s):
            nodes.append(["call", int(m[1], 16), None])
        elif NV.fullmatch(s):
            continue  # generated only for proven-clean calls by vector_carry
        elif (m := re.fullmatch(r"(if\s*\(.*\)\s*)?goto\s+(\w+)", s, re.S)) and not OBSERVE.search(s) and not OTHER_CALL.search(s):
            jumps.append((i, m[2]))
            nodes.append(["branch" if m[1] else "jump", 0, None])
        elif re.match(r"return\b", s) and not OBSERVE.search(s) and not OTHER_CALL.search(s):
            nodes.append(["exit", 0, None])
        elif CONTROL.search(s) or OTHER_CALL.search(s) or OBSERVE.search(LOAD.sub("", s)):
            nodes.append(["opaque", 0, None])
        elif "xv_ldv" in s:
            for number in LOAD.findall(s):
                k = int(number, 0)
                if k >= 128:
                    return None
                nodes.append(["load", 1 << k, None])
    if blocks:
        return None
    for i, label in jumps:
        if label not in labels:
            return None
        nodes[i][1] = labels[label]
    return nodes


def solve(nodes, facts, edits=None):
    """Greatest fixed point, so an unresolved cycle cannot justify omitting a store."""
    live = [UNKNOWN] * len(nodes) + [EXIT]
    changed = True
    while changed:
        changed = False
        for i in reversed(range(len(nodes))):
            kind, value, _ = nodes[i]
            before = live[i + 1]
            if kind == "store":
                before &= ~(value | value << 128)
            elif kind == "load":
                before |= value | value << 128
            elif kind == "call":
                callee = facts.get(value, UNKNOWN)
                reads = callee & ALL
                before = reads | reads << 128 | (before & ((callee >> 128) | (callee & EXIT)))
            elif kind == "exit":
                before = EXIT
            elif kind == "opaque":
                before = UNKNOWN
            elif kind == "jump":
                before = live[value]
            elif kind == "branch":
                before |= live[value]
            if live[i] != before:
                live[i] = before
                changed = True
    if edits is not None:
        for i, (kind, bit, span) in enumerate(nodes):
            if kind == "identity" or (kind == "store" and not (live[i + 1] & (bit << 128))):
                edits.append(span)
    return live[0]


def summaries(graphs, clean):
    facts = dict.fromkeys(clean, EXIT)
    callers = defaultdict(set)
    todo = set(graphs)
    for pc, nodes in graphs.items():
        for kind, value, _ in nodes:
            if kind == "call":
                callers[value].add(pc)
    while todo:
        pc = todo.pop()
        result = solve(graphs[pc], facts)
        if result != facts.get(pc, UNKNOWN):
            facts[pc] = result
            todo.update(callers[pc])
    return facts


def eliminate(text, facts):
    nodes = graph(text)
    edits = []
    if nodes:
        solve(nodes, facts, edits)
    if not edits:
        return text, 0
    parts, prev = [], 0
    for start, end in edits:
        parts.append(text[prev:start])
        parts.append(";")  # keep an empty labelled statement legal
        prev = end
    return "".join(parts) + text[prev:], len(edits)
