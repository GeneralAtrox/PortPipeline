"""Bounded jump tables recovered from the instructions that lead to one jump."""
from bisect import bisect_right
from .noreturn import writes
from .bounds import guard
from iced_x86 import InstructionInfoFactory
from x64.decode import name, Flow, K, Reg, size


def arithmetic(i, steps):
    """Undo one step between a guarded length and its table index.

    CRT block copies jump on (length+31 & -32) >> 5. Each step maps the largest
    guarded value forward to the largest index. Returns the source register.
    """
    n = Reg.size(i.op0_register)
    if n < 4:
        return
    if name(i) == 'lea':
        # A no-op displacement is a plain copy. Negative ones could wrap.
        if i.memory_index or not Reg.is_gpr(i.memory_base) or i.memory_displacement > 65536:
            return
        steps.append(lambda v, d=i.memory_displacement: v+d)
        return Reg.full_register(i.memory_base)
    if not K.IMMEDIATE8 <= i.op1_kind <= K.IMMEDIATE32TO64:
        return
    value = i.immediate(1) & ((1 << 8*n)-1)
    if name(i) == 'shr' and value < 8*n:
        steps.append(lambda v: v >> value)
    elif name(i) == 'and' and value and value | (value-1) == (1 << 8*n)-1:
        steps.append(lambda v: v & value)
    else:
        return
    return Reg.full_register(i.op0_register)


def computed_bound(trail, load):
    """Propagate a proven unsigned length through a rounded block index."""
    info = InstructionInfoFactory()
    reg, steps = load.memory_index, []
    for j in reversed(range(len(trail))):
        i = trail[j]
        if (steps and name(i) == 'cmp' and Reg.full_register(i.op0_register) == reg
                and Reg.size(i.op0_register) >= 4):
            # The short-copy path can jump directly past the loop's JAE.
            # Join its independent upper bound with the loop exit bound.
            limit = guard(trail[j:], 0, info)
            if limit:
                top = limit-1
                for k, branch in enumerate(trail[:j]):
                    if (branch.flow_control != Flow.CONDITIONAL_BRANCH or
                            not i.next_ip <= branch.near_branch_target <= trail[-1].next_ip):
                        continue
                    cmp = trail[k-1] if k else None
                    if (not cmp or name(cmp) != 'cmp' or cmp.op0_register != i.op0_register
                            or not K.IMMEDIATE8 <= cmp.op1_kind <= K.IMMEDIATE32TO64
                            or name(branch) not in ('jb', 'jbe')
                            or branch.near_branch_target != trail[j+1].next_ip):
                        return
                    top = max(top, cmp.immediate(1)-(name(branch) == 'jb'))
                for step in reversed(steps):
                    top = step(top)
                return top+1
        if not writes(info, i, reg):
            continue
        if Reg.full_register(i.op0_register) != reg or Reg.size(i.op0_register) < 4:
            return
        if name(i) in ('mov', 'movsxd') and Reg.is_gpr(i.op1_register):
            reg = Reg.full_register(i.op1_register)
        else:
            reg = arithmetic(i, steps)
            if not reg:
                return


def constant_bound(trail, load):
    """One more than the largest immediate this path gives the index.

    MSVC drops the guard when CMOV picks between two constants. Follow every
    source back to its own immediate. This says nothing about other paths into
    the dispatch, such as a loop's back edge, so it is not a table size.
    """
    info = InstructionInfoFactory()
    first = len(trail)

    def values(reg, end):
        nonlocal first
        for j in reversed(range(end)):
            i = trail[j]
            if not writes(info, i, reg):
                continue
            first = min(first, j)
            if Reg.full_register(i.op0_register) != reg or Reg.size(i.op0_register) < 4:
                return
            if name(i) == 'mov' and K.IMMEDIATE8 <= i.op1_kind <= K.IMMEDIATE32TO64:
                return {i.immediate(1) & 0xffffffffffffffff}
            if not Reg.is_gpr(i.op1_register) or Reg.size(i.op1_register) < 4:
                return
            other = values(Reg.full_register(i.op1_register), j)
            if name(i) in ('mov', 'movsxd'):
                return other
            kept = values(reg, j) if name(i).startswith('cmov') else None
            return other | kept if other and kept else None

    found = values(load.memory_index, len(trail))
    if (not found or max(found) > 65535 or any(
            i.flow_control in (Flow.CONDITIONAL_BRANCH, Flow.UNCONDITIONAL_BRANCH)
            and trail[first].ip < i.near_branch_target <= load.ip for i in trail)):
        return
    return max(found)+1


def inline_extent(pe, table, owner, jump):
    """Count leading entries of an inline MSVC table that stay in its function.

    A leaf has no unwind range, so the gap between its neighbours stands in.
    """
    def region(va):
        return owner(va) or ~bisect_right(pe.starts, va-pe.base)

    home, count = region(jump), 0
    while count < 65536 and region(table+4*count) == home == region(table+4*count+3):
        try:
            target = pe.base+pe.word(table+4*count-pe.base)
        except ValueError:
            break
        if region(target) != home or not pe.executable(target):
            break
        count += 1
    return count


def table_shape(trail, jump):
    """An indexed 32-bit load feeding this jump, whether or not it was recovered."""
    if jump.op0_kind != K.REGISTER:
        return False
    return any(name(i) in ('mov', 'movsxd') and i.op1_kind == K.MEMORY and i.memory_index
               and i.memory_index_scale == 4 and size(i, 1) == 4 for i in trail[-6:]) and any(
               name(i) == 'add' and i.op0_register == jump.op0_register for i in trail[-6:])
