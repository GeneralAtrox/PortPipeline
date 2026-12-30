"""Deadline-guarded ROM blocks with native interior instruction entries.
Nearest existing: tools/m68k_translate.py - Saturn has a different event
loop, mutable program memory and no cartridge mapper.
"""
from collections import Counter
from functools import cache
from pathlib import Path
import re
import struct
import subprocess

from gen_nativise import Optimizer, passes, ram

KIT = Path(__file__).resolve().parent
READ = re.compile(r"m_rd\(([^,]+), ([124])\)")
WRITE = re.compile(r"m_wr\(([^,]+), ([124]), (.+)\);")


@cache
def clocks():
    subprocess.run(["cl", "/nologo", "/W4", "/WX", "/D_CRT_SECURE_NO_WARNINGS",
                    KIT/"clock_table.c", "/Fe:clock_table.exe", "/link", "/WX"], check=True)
    subprocess.run([Path("clock_table.exe").resolve()], check=True)
    return struct.unpack("<65536i", Path("clock_table.bin").read_bytes())


def prepare(x, table):
    op = x.op
    x.target = x.call = None
    if op >> 12 == 6 or op & 0xf0f8 == 0x50c8:
        disp = x.ram[x.pc+1:x.pc+2] if x.length == 2 else x.ram[x.pc+2:x.nxt]
        x.target = x.pc + 2 + int.from_bytes(disp, "big", signed=True)
        if op >> 8 == 0x61:
            x.call = x.target
    if op in (0x4eb8, 0x4eb9, 0x4eba, 0x4ef8, 0x4ef9, 0x4efa):
        addr = int.from_bytes(x.ram[x.pc+2:x.nxt], "big", signed=True)
        x.target = addr + (x.pc+2 if op & 7 == 2 else 0)
        if not op & 64:
            x.call = x.target
    x.base = 4*x.nwords + table[op]
    # MOVE can read a device before fetching its destination extensions.
    x.late = 2*(x.nxt-x.read_pc) if op >> 12 in (1, 2, 3) and hasattr(x, "read_pc") else 0
    x.body = []
    x.width = 0
    x.store = False
    transfers = 0
    addresses = set()
    for line in x.lines:
        if x.falls and line == f"m68k.pc = 0x{getattr(x, 'read_pc', -1):x}u;":
            continue
        if line == "m68k.cyc += 2;" and op >> 12 == 0:
            x.base += 2
            continue
        if op >> 12 == 14 and op & 192 != 192 and not op & 32 and "m68k.cyc" in line:
            x.base += 2*((op >> 9 & 7) or 8)
            line = line.split(" m68k.cyc")[0]
        for access in [READ.search(line), WRITE.search(line)]:
            if access:
                addresses.add(getattr(x, "absolute", {}).get(access[1]))
                x.width = int(access[2])
                transfers += 8 if x.width == 4 else 4
        x.store |= "m_wr(" in line
        if "m_push32(" in line or "m_pop32(" in line:
            transfers += 8
        x.body.append(line.replace("exception(", "gen_exception("))
    text = " ".join(x.body)
    x.address = addresses.pop() if len(addresses) == 1 else None
    x.absolute_ram = x.address is not None and ram(x.address, x.width)
    x.variable = (op & 0xf0c0 == 0x50c0 or op & 0xf0ff == 0x6000)
    x.barrier = (x.term or not x.falls or x.variable or any(k in text for k in
                 ("return 1;", "set_sr(", "stopped", "m68k.cyc", "m_push32(", "m_pop32(")))
    x.cost = x.base + transfers
    extra = 0
    if "div_clocks" in text:
        extra = 154
    elif "mul_clocks" in text:
        extra = 66
    elif "shift(" in text and "m68k.cyc" in text:
        extra = 126
    elif "gen_exception(" in text:
        extra = 38
    elif x.barrier:
        extra = 6
    x.bound = x.cost + extra


def partition(cases, leaders):
    heads = set(leaders)
    table = clocks()
    for x in cases:
        prepare(x, table)
        if x.target is not None:
            heads.add(x.target)
    blocks = []
    for x in cases:
        if (not blocks or x.pc in heads or len(blocks[-1]) >= 16 or
                blocks[-1][-1].barrier or blocks[-1][-1].nxt != x.pc or
                blocks[-1][0].pc // 0x80000 != x.pc // 0x80000):
            blocks.append([])
        blocks[-1].append(x)
    return blocks


def operations(x, offset=None):
    """Rewrite bus calls in original order, preserving the extension PC."""
    pc = getattr(x, "read_pc", x.nxt)
    t = offset - (x.cost-x.base) if offset is not None else 0
    for line in x.body:
        access = READ.search(line) or WRITE.search(line)
        if access:
            a, size = access[1], int(access[2])
            t += 8 if size == 4 else 4
            if access.re is READ:
                t -= x.late
                call = (f"gen_rd({a}, {size}, {pc}u)" if offset is None else
                        f"gen_read({a}, {size}, {pc}u, {t}u, &paid)")
            else:
                call = (f"gen_wr({a}, {size}, {access[3]});" if offset is None else
                        f"gen_write({a}, {size}, {access[3]}, {t}u, &paid);")
            line = line[:access.start()] + call + line[access.end():]
        yield line
        if access and access.re is READ and x.late:
            if offset is None:
                yield f"m68k.cyc += {x.late}u;"
            else:
                t += x.late


def charge(x, base):
    dynamic = f" + condition_clocks({x.op}u)" if x.variable else ""
    return f"m68k.cyc += {base-x.late}u{dynamic};"


def one(x, base, poll=""):
    lines = list(operations(x))
    if lines and "gen_exception(8)" in lines[0]:
        lines[0] = lines[0].replace("gen_exception", f"m68k.cyc += {base-x.base+4}u; gen_exception")
        lines.insert(1, charge(x, base))
    else:
        lines.insert(0, charge(x, base))
    if poll:
        lines[-1] = lines[-1].replace("return 1;", poll + " return 1;")
    if x.falls:
        lines.append(f"m68k.pc = {x.nxt}u;")
    if not lines[-1].endswith("return 1;"):
        lines.append("return 1;")
    return " ".join(lines)


def fast(block, opt, stats):
    key = block[0].pc
    plan = opt.charges(key)
    loop = opt.loop(block)
    poll = opt.poll(block)
    leaf = opt.leaf(block[-1])
    if len(block) == 1 and not (loop or leaf or plan[0].cold):
        return []
    stats["loops"] += bool(loop)
    stats["polls"] += bool(poll)
    stats["leaves"] += bool(leaf)
    limit = sum(x.bound for x in block)
    lines = [f"if (!sampled_hint && (s32)(gen_event_cyc-m68k.cyc) > {limit}"
             f" && {block[-1].nxt}u <= gen_fast_rom_end) {{", *loop]
    if poll and "start" in poll:
        lines.append("u32 start = m68k.cyc;")
    # A synchronous store exits before any subsequent cold edge.
    if next((c.cold for x, c in zip(block, plan) if c.cold or x.store), False):
        lines.append("u32 paid = 0;")
    pending = 0
    for i, (x, c) in enumerate(zip(block, plan)):
        last = i == len(block)-1
        code = [f"gen_visit({x.pc}u);"] if i else []
        if x.barrier:
            if i:
                code.append(f"native += {i}u; steps += {i}u;")
            if leaf:
                if pending:
                    code.append(f"m68k.cyc += {pending}u;")
                    pending = 0
                code.extend(leaf)
            code.append(one(x, pending+x.base, poll))
        else:
            pending = c.offset
            if c.flush or (x.width and not c.cold):
                code.append(charge(x, pending - (x.cost-x.base)))
                pending = 0
                code.extend(operations(x))
                if not last and not poll:
                    # A device read can wait. A store may change the map or
                    # enable an interrupt. Re-enter through the dispatcher.
                    stop = "" if x.store else f"if ((s32)(gen_event_cyc-m68k.cyc) <= {limit}) "
                    code.append(stop + f"{{ steps += {i}u; native += {i}u; m68k.pc = {x.nxt}u; return 1; }}")
                    if x.store:
                        lines.append("{ " + " ".join(code) + " }")
                        break
            else:
                code.extend(operations(x, pending if c.cold else None))
                if c.cold and not last:
                    code.append(f"if (paid) {{ m68k.cyc += {pending}u-paid; native += {i}u; "
                                f"steps += {i}u; m68k.pc = {x.nxt}u; return 1; }}")
            if last:
                if pending:
                    sub = "-paid" if c.cold else ""
                    code.append(f"m68k.cyc += {pending}u{sub};")
                code.append(f"native += {i}u; steps += {i}u; m68k.pc = {x.nxt}u; return 1;")
        lines.append("{ " + " ".join(code) + " }")
    return lines + ["}"]


def shard_body(block, opt, stats):
    body = fast(block, opt, stats)
    stats["fast_charges"] += sum(line.split("if (paid)")[0].count("m68k.cyc +=") for line in body)
    lines = []
    for i, x in enumerate(block):
        lines.append(f"case {x.pc}u:")
        if not i:
            lines += body
        lines.append("{ " + one(x, x.base) + " }")
    return lines


def generate_blocks(cases, option, leaders=(), native=()):
    """native: gen_native_c.py's (pc, C) switch cases. Their routines are already absent from cases."""
    blocks = partition(cases, leaders)
    opt = Optimizer(blocks, passes(option))
    # A hook at the start of a collapsed loop or an inlined leaf must still
    # return to the dispatcher on every visit, even with timing passes on.
    for pc in leaders:
        opt.leaves.pop(pc, None)
        opt.counted.pop(pc, None)
        opt.polls.pop(pc, None)
    stats = Counter(instructions=len(cases), blocks=len(blocks))
    groups = []
    bodies = [(pc, [f"case {pc}u: {code}"]) for pc, code in native]
    bodies += [(b[0].pc, shard_body(b, opt, stats)) for b in blocks]
    for start, lines in sorted(bodies):
        if not groups or len(groups[-1][1])+len(lines) > 344:
            groups.append((start, []))
        groups[-1][1].extend(lines)
    names = []
    decl = []
    entries = []
    for n, (start, lines) in enumerate(groups):
        name = f"gen_{n:02d}"
        decl.append(f"int {name}(u32 pc);")
        entries.append(f"{{{start}u,{name}}},")
        path = Path(name+".c")
        names.append(path.name)
        path.write_text("\n".join(['#include "gen_inline_mem.h"', f"int {name}(u32 pc) {{",
                                   "switch (pc) {", *lines, "default: return 0; } }", ""]))
    dispatch = ['#include "gen_inline_mem.h"']
    for items in (decl, entries):
        if items is entries:
            dispatch.append("static const struct { u32 start; int (*fn)(u32); } table[] = {")
        dispatch.extend(" ".join(items[i:i+16]) for i in range(0,len(items),16))
    # The directory selects the last shard beginning at or before each
    # page. Only a shard boundary inside this page needs a second test.
    from bisect import bisect_right
    starts = [start for start, _ in groups]
    top = max([x.pc for x in cases[-1:]] + [pc for pc, _ in native])
    shift = max(8, top.bit_length()-13)
    pages = [str(max(0, bisect_right(starts, i<<shift)-1))
             for i in range((top >> shift)+1)]
    dispatch.extend(["};", "static const u16 page[] = {"])
    dispatch.extend(",".join(pages[i:i+96])+"," for i in range(0,len(pages),96))
    dispatch.extend(["};", "int translated(void) {", "u32 pc = m68k.pc & 0xffffff;",
                     f"if (pc > {top}u) return 0;",
                     f"unsigned lo = page[pc >> {shift}];",
                     "while (lo+1 < sizeof table/sizeof table[0] && table[lo+1].start <= pc) ++lo;",
                     "return table[lo].fn(pc); }"])
    if len(dispatch) > 350:
        raise ValueError("dispatch table exceeds shard size")
    Path("gen_dispatch.c").write_text("\n".join(dispatch)+"\n")
    Path("gen_sources.txt").write_text("\n".join(names+["gen_dispatch.c"])+"\n")
    print("Genesis timing", option, dict(stats), "shards", len(groups), flush=True)
