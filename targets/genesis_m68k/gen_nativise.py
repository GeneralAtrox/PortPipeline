"""Genesis proofs for the portable timing transforms.
Nearest existing: translate.py - supplies instruction semantics, not bus effects.
"""
from dataclasses import replace
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "port/tools"))
from nativiser_timing import (ConsoleTimingSpec, TimingCFG, TimingOp, PURE, TIME_OBS,
                              TIME_STALL, SCHED_SYNC, coalesce_ebb, hoist_counted_loops,
                              collapse_poll_loops, summarize_leaf_cycles)


def ram(a, n):
    return 0xe00000 <= a <= 0x1000000-n


def classify(op):
    if not op.width:
        return PURE
    a = op.address
    if a is None:
        return SCHED_SYNC if op.store else TIME_STALL
    if ram(a, op.width):
        return PURE
    if 0xa00000 <= a < 0xa10000 or a in (0xa11100, 0xa11200) or 0xc00010 <= a <= 0xc00017:
        return TIME_STALL if op.store else TIME_OBS
    if 0xc00000 <= a < 0xc00004:
        return TIME_STALL
    if 0xc00004 <= a < 0xc0000c and not op.store:
        return TIME_OBS
    return SCHED_SYNC


def deadline(a, n, at):
    if a not in (0xc00004, 0xc00005, 0xc00008, 0xa11100) or n > 2:
        return None
    if (a & 1 and n != 1) or (a == 0xc00008 and n != 1):
        return None
    return f"(start + {at}u + gen_poll_distance({a}u, {n}, start + {at}u))"


SPEC = ConsoleTimingSpec("m68k.cyc", "gen_event_cyc", "steps", ram,
                         lambda a, n: False, classify, deadline)
PASSES = {"dead_timing", "inline_mem", "wait_loops", "counted_loops", "leaf_cycles"}


def passes(option):
    if option == "off":
        return set()
    if option == "on":
        return PASSES
    selected = set(option.split(","))
    if selected - PASSES:
        raise ValueError(f"unknown timing passes: {sorted(selected-PASSES)}")
    return selected


def poll_op(ins):
    # Only immediate compare, TST and BTST with a fixed absolute operand,
    # followed by an EQ/NE test. All three fully define Z on every pass.
    op = ins.op
    if op & 63 not in (56, 57):
        return
    n = 2 if op & 1 == 0 else 4
    a = int.from_bytes(ins.ram[ins.nxt-n:ins.nxt], "big", signed=True) & 0xffffff
    if op & 0xffc0 == 0x0800:
        width = 1
    elif op >> 8 in (0x4a, 0x0c) and op & 192 != 192:
        width = 1 << (op >> 6 & 3)
    else:
        return
    return TimingOp(ins.cost, address=a, width=width, invariant=True, idempotent=True,
                    writes=frozenset({"z"}))


def stream(ins, counter):
    # MOVE from a register or postincrement source to a distinct (An)+.
    op = ins.op
    if op >> 12 not in (1, 2, 3) or op >> 6 & 7 != 3 or op >> 3 & 7 not in (0, 3):
        return
    src, dst = op & 7, op >> 9 & 7
    width = {1: 1, 2: 4, 3: 2}[op >> 12]
    if 7 in (src, dst) or src == (dst if op & 8 else counter):
        return
    cond = f"gen_ram_span(m68k.a[{dst}], n*{width}u)"
    if op & 8:
        cond += f" && gen_read_span(m68k.a[{src}], n*{width}u)"
    return cond


def describe(ins):
    if ins.op == 0x4e75:
        return TimingOp(16, control="return", width=4, guarded=True)
    if ins.call is not None:
        return TimingOp(ins.cost, control="call", target=ins.call)
    if ins.barrier:
        return TimingOp(ins.cost, SCHED_SYNC, maximum=ins.bound, control="end")
    # Only classify a literal device address statically. Even apparently
    # fixed ROM and RAM go through a full-span guard in the emitted code.
    device = ins.address is not None and 0xa00000 <= ins.address < 0xe00000
    return TimingOp(ins.cost, address=ins.address if device else None, width=ins.width,
                    store=ins.store, guarded=bool(ins.width))


class Optimizer:
    def __init__(self, blocks, enabled):
        self.enabled = enabled
        self.blocks = {b[0].pc: b for b in blocks}
        self.ops = {key: tuple(map(describe, b)) for key, b in self.blocks.items()}
        self.leaves = summarize_leaf_cycles(SPEC, TimingCFG(self.ops)) if "leaf_cycles" in enabled else {}
        self.counted, self.polls, self.guards = {}, {}, {}
        for key, b in self.blocks.items():
            last = b[-1]
            if last.target != key:
                continue
            if last.op & 0xfff8 == 0x51c8 and "counted_loops" in enabled:
                counter = last.op & 7
                ops = list(self.ops[key][:-1])
                if len(b) == 2 and (guard := stream(b[0], counter)):
                    self.guards[key] = guard
                    ops[0] = TimingOp(b[0].cost, width=b[0].width, store=True,
                                      guarded=True, invariant=True)
                elif any(x.width or x.barrier or re.search(rf"setd\({counter},|m68k.d\[{counter}\]",
                                                             " ".join(x.body)) for x in b[:-1]):
                    continue
                ops.append(TimingOp(10, control="count", target=key, writes=frozenset({counter})))
                self.counted.update(hoist_counted_loops(SPEC, TimingCFG({key: tuple(ops)})))
            if len(b) == 2 and last.op >> 8 in (0x66, 0x67) and "wait_loops" in enabled:
                first = poll_op(b[0])
                if first:
                    branch = TimingOp(10, control="poll", target=key, reads=frozenset({"z"}))
                    self.polls.update(collapse_poll_loops(SPEC, TimingCFG({key: (first, branch)})))

    def charges(self, key):
        # Absolute work RAM operands can be folded even with dynamic
        # inlining disabled. A guarded address still uses the normal cold
        # bus handler in case an access spans the end of RAM.
        ops = self.ops[key]
        if key in self.polls:
            return coalesce_ebb(SPEC, ops, False)
        if "inline_mem" in self.enabled:
            return coalesce_ebb(SPEC, ops)
        if "dead_timing" in self.enabled:
            ops = tuple(replace(o, guarded=o.guarded and x.absolute_ram)
                        for o, x in zip(ops, self.blocks[key]))
            return coalesce_ebb(SPEC, ops)
        return coalesce_ebb(SPEC, ops, False)

    def loop(self, b):
        key, reg = b[0].pc, b[-1].op & 7
        if key not in self.counted:
            return []
        plan = self.counted[key]
        lines = [f"u32 n = {plan.limit}; u32 left = m68k.d[{reg}] & 65535u;",
                 "if (n > left) n = left;",
                 f"if (n && ({self.guards.get(key, '1')})) {{"]
        lines += [f"gen_visit({x.pc});" for x in b[1:]]
        if len(b) > 1:
            lines.append("for (u32 i=0; i<n; ++i) {")
        for x in b[:-1]:
            text = " ".join(x.body)
            text = text.replace("m_rd(", "gen_load(").replace("m_wr(", "gen_store(")
            lines.append("{ " + text + " }")
        if len(b) > 1:
            lines.append("}")
        lines += [f"setd({reg}, 1, left-n);", SPEC.commit("n", plan.clocks, plan.steps),
                  f"native += n*{plan.steps}u; steps--; native--; m68k.pc = {key}u; return 1; }}"]
        return lines

    def poll(self, b):
        key = b[0].pc
        if key not in self.polls:
            return ""
        plan = self.polls[key]
        return (f"u32 skip = {plan.limit}; " + SPEC.commit("skip", plan.clocks, plan.steps)
                + f" native += skip*{plan.steps}u;")

    def leaf(self, ins):
        # Inline a bounded call/return pair. A7 is the only memory operand
        # and no body instruction may inspect or change the return stack.
        key = ins.call
        if key not in self.leaves:
            return []
        plan = self.leaves[key]
        b = self.blocks[key]
        if plan.steps > 8 or any("m68k.a[7]" in " ".join(x.body) for x in b[:-1]):
            return []
        cost = ins.cost + plan.clocks
        lines = [f"if (gen_ram_span(m68k.a[7]-4, 4) && {b[-1].nxt}u <= gen_fast_rom_end"
                 f" && (s32)(gen_event_cyc-m68k.cyc) > {cost}) {{",
                 f"gen_store(m68k.a[7]-4, 4, {ins.nxt}u);"]
        for x in b:
            lines.append(f"gen_visit({x.pc});")
            if x != b[-1]:
                lines.append("{ " + " ".join(x.body) + " }")
        lines += [SPEC.commit("1u", cost, plan.steps), f"native += {plan.steps}u;",
                  f"m68k.pc = {ins.nxt}u; return 1; }}"]
        return lines
