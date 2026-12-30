"""SH-4 FunctionTranslator methods, ControlFlow."""
from __future__ import annotations

import re

from .translate_model import (
    F, SCRATCH, STATE, TranslateError, disasm, h, reads, regkey, writes
)

PR_TEST = re.compile(r"^(\s*)if \(pr == (0x[0-9a-f]+u)\) goto (L_\w+);$")


def pr_switches(body):
    """The finished body with each run of two or more of pr_dispatch's tests (distinct addresses) as one switch, so a
    return costs one jump however many places the function returns to. The loops and if blocks are laid out before
    this, from the plain tests."""
    out, k = [], 0
    while k < len(body):
        run = []
        while k + len(run) < len(body):
            m = PR_TEST.match(body[k + len(run)])
            if not m or (run and m.group(1) != run[0].group(1)) or m.group(2) in [x.group(2) for x in run]:
                break
            run.append(m)
        if len(run) < 2:
            out.append(body[k])
            k += 1
            continue
        out.append(run[0].group(1) + "switch (pr) { " + " ".join(f"case {m.group(2)}: goto {m.group(3)};" for m in run) +
                   " default: break; }")
        k += len(run)
    return out


class ControlFlow:
    def translate(self):
        self.has_calls = False
        self.discover()
        self.fpu_modes()
        # the addresses PR is set to on purpose (lds Rm,pr, a local subroutine's return): a tail call's callee returns
        # to these. The calls' own returns below are for rts only: after a tail call PR is the callee's, not the stale
        # return address of an earlier call (dispatching on that looped Crazy Taxi 8c051ee4 back into itself)
        self.pr_lds = set(self.pr_targets)
        rets = self.call_returns() - self.pr_targets
        if rets:
            self.pr_targets |= rets
            self._entry_pr = None   # (holds_entry_pr follows the returns to pr_targets)
        self.fpu_all = self.sig.fpu_state or any(self.insns[a].op == "frchg" for a in self.insns)
        # The port shares scratch registers even with unresolved callees and harnesses predating TcOut's scratch metadata.
        self.state = set(STATE) | {F(k) for k in (range(16) if self.fpu_all else range(12, 16))} | set(self.sig.r_out)
        self.entry_dirty = set()
        if self.sp_input:
            self.state.update(SCRATCH)
            self.entry_dirty = {st for _, _, st in self.sig.params} & SCRATCH
            self.use(*self.entry_dirty)
        if self.sig.t_state:
            self.state.add("t")     # sh4_t / sh4_set_t at calls and exits (TcTflag)
        allv = [self.insns[a] for a in sorted(self.primary)] + [self.insns[a] for a in sorted(self.slots)]
        self.pr_read = any(x.op in ("sts", "sts.l") and x.imm == 2 for x in allv)
        if self.pr_targets:
            self.pr_read = True      # pr is a live value: calls set it, returns read it
            self.use("pr")
            for v in self.pr_targets:
                self.label(v)
        items = []   # ("label", addr) | ("line", text)
        falls = self.entry  # the code starts at the entry, which need not be the lowest address
        consts = {}
        prev = None
        for a in sorted(self.primary):
            if falls is not None and falls != a:
                items += self.fall_stmt(prev, falls)
                if prev is not None:
                    self.span[prev][1] = len(items)
            if a in self.leaders:
                items.append(("label", a))
                if self.instrument:
                    items.append(("line", self.cv("block", a)))
                consts = {}
            elif falls is None:
                # not a leader and nothing falls here: unreachable by layout (cannot happen in a traversal)
                raise TranslateError(f"{a:08x} reached but not laid out")
            i = self.insns[a]
            self.cur = a
            cm = f"/* {a:08x}  {disasm(i)} */" if self.comments else None
            if i.op in ("bt", "bf", "bt/s", "bf/s", "bra", "rts", "bsr", "bsrf", "jsr", "braf", "jmp", "bsrl"):
                slot = self.insns.get(a + 2) if i.delayed else None
                if cm and slot:
                    cm = f"/* {a:08x}  {disasm(i)}; {a + 2:08x}  {disasm(slot)} */"
                lines, falls = self.emit_branch(i, slot, consts)
                if slot:
                    consts = self.const_step(slot, consts)
                if i.op in ("bsr", "bsrf", "jsr"):
                    consts = {k: v for k, v in consts.items() if k not in ("r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7", "pr")}
            else:
                lines = self.emit_insn(i, consts)
                self.emitted[a] = lines
                if self.mutation and self.mutation[0] == a:
                    lines = self.mutation[1](lines)
                consts = self.const_step(i, consts)
                falls = a + 2
            if cm:
                items.append(("line", cm))
            self.span[a] = [len(items), 0]
            items += [("line", x) for x in lines]
            self.span[a][1] = len(items)
            prev = a
        if falls is not None and prev in self.fall_out:
            items += self.fall_stmt(prev, falls)
            self.span[prev][1] = len(items)
            falls = None
        if falls is not None:
            raise TranslateError(f"flow runs off the end after {max(self.primary):08x}")
        if self.simplify:
            from . import simplify
            simplify.run(self, items)
        self.dataflow(items)
        return self.render(items)

    def fall_stmt(self, prev, falls):
        """Control falling from node prev to falls, which the layout does not put next."""
        if prev is not None and self.fall_out.get(prev) == falls:
            self.cur = prev
            lines = self.call_stmt(h(falls), tail=True)
            if self.insns[prev].op in ("bsr", "bsrf", "jsr"):
                lines = lines[1:]   # after a call the runtime holds r8..r14 already: nothing to hand over
            elif self.insns[prev].op == "frchg":
                # the frchg handed its float registers over and swapped the banks: the call takes them from the
                # runtime (the variables are the other bank's), and only the rest of the state is handed over
                lines = [f"@SWAPPED_OUT:{prev}@"] + lines[1:]
            return [("line", x) for x in lines]
        return [("line", f"goto {self.label(falls)};")]

    # ---------------------------------------------------------------------------------------------- dataflow
    def node_effect(self, a):
        """(reads, writes, call) of node a, its instruction and delay slot together. call: a call that returns
        here (r8..r14 come back from the runtime after it)."""
        i = self.insns[a]
        rd, wr = set(reads(i)), set(writes(i))
        if i.delayed and a + 2 in self.insns:
            s = self.insns[a + 2]
            rd |= reads(s)      # the slot runs first (bsr/jsr set PR after it)
            wr |= writes(s)
        call = i.op in ("bsr", "bsrf", "jsr") and bool(self.succ.get(a) or a in self.fall_out)
        if i.op != "frchg":     # (a frchg's call is the one it runs on into: after the swap, fall_stmt)
            rd |= self.call_reads.get(a, set())     # a call reads the arguments it hands over
        if i.op == "frchg":
            self.handover[a] = {r for r in self.state if r.startswith("fr")}
        slot_frchg = i.delayed and a + 2 in self.insns and self.insns[a + 2].op == "frchg"
        if a in self.slot_handover:
            self.handover[a] = {r for r in self.state if r.startswith("fr")}
        # what the node writes before its hand-over (a call's own results come after it)
        self.pre_wr[a] = (set() if slot_frchg or i.op == "frchg" else
                          set(writes(self.insns[a + 2])) if i.delayed and a + 2 in self.insns else set(writes(i)))
        if self.simplify and a in self.span:   # rewritten C may read other registers than the instruction did
            from .simplify import text_reads
            rd |= text_reads(x for kind, x in self.items_ref[self.span[a][0]:self.span[a][1]])
        return rd, wr, call

    def dataflow(self, items):
        """Dirtiness (forward) of r8..r14, then liveness (backward) of r8..r14 and pr, over the instruction graph. r8..r14 are the
        runtime's at every call and at exit: a call first hands over the ones written since the last hand-over on some path (dirty), and
        after it copies back only the ones read later (live). A hand-over reads its variables, so it counts as a use: on a path where the
        register was not written, the variable must still hold the runtime's value."""
        st = self.state | {"pr", "fr0"}     # fr0: the callee's result is copied in only where it is read
        self.pre_wr = {}
        self.tail_rets = set()
        self.items_ref = items
        rets = set()
        for kind, x in items:
            y = x.strip() if kind != "label" else ""
            if y.startswith(("@RETURN:", "@RETURN_CLEAN:", "@RETURN_SWAPPED:")):
                rets.add(int(y[y.index(":") + 1:-1]))
            if y.startswith("@RETURN_CLEAN:"):
                self.tail_rets.add(int(y[y.index(":") + 1:-1]))
        if self.pr_targets:
            for a in rets:
                self.succ[a] = list(self.succ.get(a, [])) + sorted(self.pr_lds if a in self.tail_rets else self.pr_targets)
        eff = {a: self.node_effect(a) for a in self.primary}
        ret_reads = {"fr0"} if self.sig.ret == "f32" or self.sig.fr0_result else set()
        if self.sp_input and self.sig.ret != "f32":
            ret_reads.add(self.sig.ret_reg or "r0")
            if self.sig.ret == "u64":
                ret_reads.add("r1")
        for a in rets:
            rd, wr, call = eff[a]
            # (after a tail call the result is the callee's r0)
            prs = self.pr_lds if a in self.tail_rets else self.pr_targets
            eff[a] = (rd | (set() if a in self.tail_rets else ret_reads) | ({"pr"} if prs else set()), wr, call)
        self.eff = eff
        preds = {a: [] for a in self.primary}
        for a, ss in self.succ.items():
            for b in ss:
                preds[b].append(a)
        dirty_in = {a: set() for a in self.primary}
        changed = True
        while changed:
            changed = False
            for a in sorted(self.primary):
                inn = set(self.entry_dirty) if a == self.entry else set()
                for b in preds[a]:
                    inn |= self.dirty_out(b, dirty_in)
                if inn != dirty_in[a]:
                    dirty_in[a] = inn
                    changed = True
        self.dirty_in = dirty_in
        sync = set()
        for kind, x in items:
            y = x.strip() if kind != "label" else ""
            if y.startswith("@SYNC_OUT:") or y.startswith("@RETURN:"):
                sync.add(int(y[y.index(":") + 1:-1]))
        for a in self.handover:
            sync.add(a)
        live_in = {a: set() for a in self.primary}
        live_out = {a: set() for a in self.primary}
        changed = True
        while changed:
            changed = False
            for a in sorted(self.primary, reverse=True):
                out = set()
                for b in self.succ.get(a, ()):
                    out |= live_in[b]
                rd, wr, call = eff[a]
                rd = (rd | (dirty_in[a] & self.handover.get(a, st))) if a in sync else rd
                kill = (wr | ((st - {"pr"}) if call else self.handover.get(a, set()))) & st
                inn = (rd & st) | (out - kill)
                if out != live_out[a] or inn != live_in[a]:
                    live_out[a], live_in[a] = out, inn
                    changed = True
        self.live_in, self.live_out = live_in, live_out

    def dirty_out(self, a, dirty_in):
        rd, wr, call = self.eff[a]
        if call:
            return set()
        if a in self.handover:
            return dirty_in[a] - self.handover[a]
        return dirty_in[a] | (wr & self.state)

    def dirty_at(self, a):
        """The state written since the last hand-over, at node a's call, mode switch or exit (its slot included)."""
        d = self.dirty_in[a] | (self.pre_wr[a] & self.state)
        return sorted(d & self.handover.get(a, d), key=regkey)

    def pr_dispatch(self, targets=None):
        """A return goes to PR: to one of this body's addresses that lds Rm,pr put there, else out of the function.
        (Several become one switch when the body is laid out: pr_switches.)"""
        return [f"if (pr == {h(v)}) goto {self.label(v)};" for v in sorted(self.pr_targets if targets is None else targets)]

    def returns_first(self, a):
        """Return node a may test PR before it hands the state over: a return into the body leaves the variables as they
        are, and dataflow counts what they hold as still dirty on every edge from a to pr_targets, so the next call or
        exit hands it over. Not a node that also calls or swaps the float banks: its edges carry the state after that."""
        return a not in self.direct_rets and not self.eff[a][2] and a not in self.handover
