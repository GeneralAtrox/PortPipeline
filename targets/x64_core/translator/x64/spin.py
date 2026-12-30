"""Find loops that only another thread can end.

Guest threads take turns. A loop that waits for memory inside one part never
reaches the scheduler, so the thread it waits for never runs. Its back edge has
to leave the part and count as a dispatch.

Nearest existing: locals.py windows() - proves bounded loops over an arena span,
not loops without progress of their own.
"""
from iced_x86 import InstructionInfoFactory, OpAccess
from .decode import Flow, Reg, name

LIMIT = 64  # A wait is short. Longer loops do work of their own.
PAUSED = 256  # Unless PAUSE says that they wait.
READS = {OpAccess.READ, OpAccess.COND_READ, OpAccess.READ_WRITE, OpAccess.READ_COND_WRITE}
WRITES = {OpAccess.WRITE, OpAccess.COND_WRITE, OpAccess.READ_WRITE, OpAccess.READ_COND_WRITE}
BRANCHES = (Flow.CONDITIONAL_BRANCH, Flow.UNCONDITIONAL_BRANCH)
ENDS = (Flow.UNCONDITIONAL_BRANCH, Flow.INDIRECT_BRANCH, Flow.RETURN)  # Never run on.


def edges(i):
    if i.flow_control in BRANCHES:
        yield i.near_branch_target
    if i.flow_control not in ENDS:
        yield i.next_ip


def spins(code):
    """Addresses of the branches in code that close a wait."""
    loops = [(pc, i.near_branch_target) for pc,i in code.items()
             if i.flow_control in BRANCHES and i.near_branch_target <= pc and i.near_branch_target in code]
    if not loops:
        return set()
    info = InstructionInfoFactory()
    before, facts = {}, {}
    for pc,i in code.items():
        for t in edges(i):
            before.setdefault(t,[]).append(pc)

    def fact(pc):
        """Registers read and written, or None when the instruction ends the proof."""
        if pc not in facts:
            i = code[pc]
            used = info.info(i)
            atomic = i.has_lock_prefix or name(i) == 'xchg'
            if (i.flow_control not in (Flow.NEXT, *BRANCHES)
                    or not atomic and any(u.access in WRITES for u in used.used_memory())):
                facts[pc] = None
            else:
                regs = [(Reg.full_register(u.register), u.access) for u in used.used_registers()]
                facts[pc] = ({r for r,a in regs if a in READS}, {r for r,a in regs if a in WRITES})
        return facts[pc]

    def natural(pc, top):
        body, pending = {top}, [pc]
        while pending and len(body) <= PAUSED:
            at = pending.pop()
            if at not in body:
                body.add(at)
                pending.extend(before.get(at,()))
        return body

    def inline(pc, top):
        body, at = set(), top
        while at in code and at <= pc and len(body) <= PAUSED:
            body.add(at)
            at = code[at].next_ip
        return body if pc in body else ()

    def reach(body, top, reg=None):
        """Everything in body one iteration gets to before it writes reg."""
        seen, pending = set(), [top]
        while pending:
            at = pending.pop()
            if at in body and at not in seen:
                seen.add(at)
                if reg not in fact(at)[1]:
                    pending.extend(edges(code[at]))
        return seen

    def lead(body, pc):
        """The steps every way to pc goes through, nearest first."""
        run = [pc]
        while len(into := [at for at in before.get(run[-1],()) if at in body]) == 1 and into[0] not in run:
            run.append(into[0])
        return run

    def waits(body, pc, top):
        if not body or len(body) > PAUSED:
            return False
        # PAUSE says that this is a wait, also when an iteration can take a job
        # and call it. A helper that finds no job left spins until the others end.
        if any(name(code[at]) == 'pause' for at in body):
            return True
        if len(body) > LIMIT or any(fact(at) is None for at in body) or pc not in reach(body,top):
            return False
        changed = set().union(*(fact(at)[1] for at in body))
        # A register read before it is written carries work to the next iteration.
        # An iteration may be counted from any step that always leads to pc: a
        # scan restarted by "xor eax,eax; jmp top" carries nothing past the xor.
        return any(not any(reg in fact(at)[0] for reg in changed for at in reach(body,start,reg))
                   for start in (top,*lead(body,pc)))

    return {pc for pc,top in loops if waits(inline(pc,top),pc,top) or waits(natural(pc,top),pc,top)}
