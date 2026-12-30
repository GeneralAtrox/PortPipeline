"""A function's C: one label per block, gotos for its flow, calls and tail calls handed to the runtime."""
from targets.n64_mips.translator.mipstranslate import delayslot

from .cfg import STOPS, successors, unconditional
from .lower import check, lower


def heads(nodes, tables):
    """Every address some edge goes to. The entry is first."""
    found = {min(nodes)} | {t for targets in tables.values() for t in targets}
    for ins in nodes.values():
        if ins.control:
            found.update(successors(ins))
    return found & set(nodes)


def blocks(nodes, tables):
    starts = heads(nodes, tables)
    result = {}
    for head in sorted(starts):
        pc, rows = head, []
        while pc in nodes and (pc == head or pc not in starts):
            rows.append(nodes[pc])
            if nodes[pc].control or nodes[pc].name in STOPS:
                break
            pc += 4
        result[head] = rows
    return result


def emit(nodes, tables, name):
    for ins in nodes.values():
        check(ins)
    regions = blocks(nodes, tables)

    def edge(pc):
        return f"goto L{pc:x};" if pc in regions else f"tc_tail(c,0x{pc:x}u); return;"

    lines = ['#include "tc_rt.h"', f"void {name}(Cpu *c) {{", "    " + edge(min(nodes))]
    for head, rows in reachable(regions, nodes, tables):
        lines += [f"L{head:x}: {{", "    if (c->fault) return;",
                  f"    if (c->budget < {len(rows)}u) {{ c->fault = 1; return; }}", f"    c->budget -= {len(rows)}u;"]
        prev = None
        for ins in rows:
            if ins.pc in tables:
                body = switch(ins, lower(nodes[ins.pc+4]), tables[ins.pc], edge)
            elif ins.name == "jr" and ins.s != 31:
                body = [f"u32 target = (u32)c->r[{ins.s}];", lower(nodes[ins.pc+4]), "tc_tail(c,target); return;"]
            elif unconditional(ins):
                body = [lower(nodes[ins.pc+4]), edge(ins.dest)]
            elif ins.control:
                body = delayslot.transfer(ins, lower(nodes[ins.pc+4]), edge, lambda target: f"tc_call(c,{target});")
            else:
                body = [lower(ins, prev)]
            lines += ["    " + line for line in body if line]
            prev = ins
        if not ins.control and ins.name not in STOPS:
            lines.append("    " + edge(ins.pc + 4))
        lines.append("}")
    return "\n".join([*lines, "}", ""])


def reachable(regions, nodes, tables):
    """Blocks some generated goto reaches: a label nothing uses is a warning, and warnings are errors."""
    todo, seen = [min(nodes)], set()
    while todo:
        pc = todo.pop()
        if pc in seen or pc not in regions:
            continue
        seen.add(pc)
        last = regions[pc][-1]
        todo += tables.get(last.pc) or successors(last)
    return [(pc, regions[pc]) for pc in sorted(seen)]


def switch(ins, slot, targets, edge):
    lines = [f"u32 target = (u32)c->r[{ins.s}];"]
    if slot:
        lines.append(slot)
    lines.append("switch (target) {")
    lines += [f"case 0x{t:x}u: {edge(t)}" for t in targets]
    return [*lines, "default: c->pc = target; c->fault = 7; return;", "}"]


def translate(image, start, end):
    from .cfg import discover
    nodes, tables = discover(image, start, end)
    return emit(nodes, tables, f"fn_{start:08x}")
