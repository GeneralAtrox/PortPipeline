"""Prove table extents from unsigned guards, masks and adjacent dispatches."""
from bisect import bisect_right
from iced_x86 import InstructionInfoFactory, RflagsBits
from x64.decode import R, name, Flow, K, Reg, size, Decoder
from .noreturn import VOLATILE, writes


def guard(trail, j, info):
    """JA/JAE constrain the pre-subtraction value, never a wrapped result."""
    i = trail[j]
    if name(i) not in ('cmp', 'sub') or not K.IMMEDIATE8 <= i.op1_kind <= K.IMMEDIATE32TO64:
        return
    for branch in trail[j+1:]:
        if name(branch) in ('ja', 'jae'):
            # A taken edge rejoining the dispatch path does not bound it.
            if branch.next_ip <= branch.near_branch_target <= trail[-1].next_ip:
                return
            if any(v.flow_control == Flow.CONDITIONAL_BRANCH and
                   i.next_ip <= v.near_branch_target <= trail[-1].next_ip for v in trail[:j]):
                return
            return i.immediate(1) + (name(branch) == 'ja')
        # Follow scalar moves, address generation and flag-preserving SIMD.
        # In particular, do not extend a proof through x87 stack operations.
        moves = ('lea', 'mov', 'movzx', 'movsx', 'movsxd', 'nop', 'xchg')
        if ((not Reg.is_vector_register(branch.op0_register)
                 and not (branch.op0_kind == K.MEMORY
                          and Reg.is_vector_register(branch.op1_register)
                          and name(branch) in ('movaps','movups','movdqa','movdqu','movss'))
                 and name(branch) not in moves)
                or branch.flow_control != Flow.NEXT
                or branch.rflags_modified & (RflagsBits.CF | RflagsBits.ZF)
                or (i.op0_kind == K.REGISTER and writes(info, branch, Reg.full_register(i.op0_register)))):
            break


def zero_extended(info, trail, reg, width):
    for i in reversed(trail):
        if writes(info, i, reg):
            if (name(i) == 'mov' and Reg.is_gpr(i.op1_register)
                    and Reg.size(i.op0_register) >= 4 and Reg.size(i.op1_register) >= 4):
                reg = Reg.full_register(i.op1_register)
                continue
            return (name(i) == 'movzx' and Reg.size(i.op0_register) >= 4
                    and size(i, 1) <= width)
    return False


def same_address(a, b):
    return (a.memory_segment, a.memory_base, a.memory_index, a.memory_index_scale,
            a.memory_displacement) == (b.memory_segment, b.memory_base, b.memory_index,
                                       b.memory_index_scale, b.memory_displacement)


def slot_guard(info, trail, load):
    """Bound a reloaded slot by the comparison of the slot itself.

    Moves and padding can be scheduled around the branch. A call, a store to
    the same slot or a change of its address registers ends the search.
    """
    regs = [Reg.full_register(r) for r in (load.memory_base, load.memory_index) if r]
    for j in reversed(range(len(trail))):
        i = trail[j]
        if (i.op0_kind == K.MEMORY and name(i) not in ('cmp','test')
                and (i.memory_segment,i.memory_base,i.memory_index,i.memory_index_scale) ==
                    (load.memory_segment,load.memory_base,load.memory_index,load.memory_index_scale)
                and i.memory_displacement < load.memory_displacement+size(load,1)
                and load.memory_displacement < i.memory_displacement+size(i,0)):
            return None
        if i.op0_kind == K.MEMORY and same_address(i, load):
            # A memory SUB overwrites the slot with a possibly wrapped result.
            if name(i) == 'cmp' and size(i, 0) == size(load, 1):
                return guard(trail, j, info)
            return None
        if (i.flow_control in (Flow.CALL, Flow.INDIRECT_CALL)
                or any(writes(info, i, r) for r in regs)):
            return None


def repeated_address(trail, j, info):
    """MSVC can recompute a checked offset, including before a byte remap."""
    lea = trail[j]
    reg = Reg.full_register(lea.op0_register)
    sources = {Reg.full_register(r) for r in (lea.memory_base, lea.memory_index) if r}
    if not sources or reg in sources:
        return
    bound = None
    for k in reversed(range(j)):
        i = trail[k]
        if any(writes(info, i, src) for src in sources):
            break
        if writes(info, i, reg):
            if name(i) == 'lea' and i.op0_register == lea.op0_register and same_address(i, lea):
                return bound
            break
        if name(i) == 'cmp' and i.op0_register == lea.op0_register:
            limit = guard(trail, k, info)
            if limit is not None:
                bound = limit if bound is None else min(limit, bound)


def index_bound(trail, load):
    """Slice the scaled operand back to its defining mask or unsigned guard."""
    info = InstructionInfoFactory()
    reg, width = load.memory_index, 8
    remap = bound = mask = None
    guards = {}
    for j in reversed(range(len(trail))):
        i = trail[j]
        dst = i.op0_register
        same = (Reg.full_register(dst) == reg and not R.AH <= dst <= R.BH)
        immediate = K.IMMEDIATE8 <= i.op1_kind <= K.IMMEDIATE32TO64
        # A copy can precede the comparison of its source. Carry guards
        # backwards to that copy, expiring each on any intervening write.
        for other in list(guards):
            if writes(info, i, other):
                del guards[other]
        if (Reg.is_gpr(dst) and not R.AH <= dst <= R.BH
                and (limit := guard(trail, j, info)) is not None):
            if same and name(i) == 'sub':
                break
            checked = Reg.full_register(dst)
            n = Reg.size(dst)
            if n < 4 and zero_extended(info, trail[:j], checked, n):
                n = 4
            if checked in guards and guards[checked][0] == n:
                limit = min(limit, guards[checked][1])
            guards[checked] = (n, limit)
        if reg in guards and guards[reg][0] >= min(width, 4):
            limit = guards[reg][1]
            bound = limit if bound is None else min(bound, limit)
        if name(i) == 'cdqe' and reg == R.RAX:
            width = min(width, 4)
            continue
        if not writes(info, i, reg):
            continue
        if not same or Reg.size(dst) < min(width, 4):
            break
        if name(i) == 'and' and immediate:
            # An AND cannot increase the unsigned value. Keep looking for a
            # tighter guard on its input, stopping at any unrelated definition.
            mask = i.immediate(1) if mask is None else mask & i.immediate(1)
            continue
        if name(i) in ('mov', 'movzx', 'movsxd') and Reg.is_gpr(i.op1_register):
            if R.AH <= i.op1_register <= R.BH:
                break
            reg = Reg.full_register(i.op1_register)
            width = min(width, Reg.size(i.op1_register))
            if reg in guards and guards[reg][0] >= min(width, 4):
                limit = guards[reg][1]
                bound = limit if bound is None else min(bound, limit)
            continue
        if bound is not None or mask is not None:
            break
        if name(i) == 'lea':
            bound = repeated_address(trail, j, info)
            break
        # GCC compares the slot itself, then reloads it on the fall-through.
        if (name(i) in ('mov', 'movzx', 'movsxd') and i.op1_kind == K.MEMORY
                and (limit := slot_guard(info, trail[:j], i)) is not None):
            return limit, remap, False
        if (name(i) == 'movzx' and i.op1_kind == K.MEMORY and size(i, 1) == 1
                and i.memory_index_scale == 1 and remap is None
                and load.memory_base in (i.memory_base, i.memory_index)):
            reg = i.memory_index if i.memory_base == load.memory_base else i.memory_base
            if not reg or any(writes(info, v, load.memory_base) for v in trail[j:]):
                break
            remap, width = i.memory_displacement, 8
            continue
        break
    if mask is not None and (bound is None or mask+1 < bound):
        return mask+1, remap, True
    return bound, remap, False


def decrement_bound(trail, load):
    """MSVC checks (unsigned)(value-1) in a temporary, then uses DEC/MOVSXD.

    Comparing value alone does not exclude zero. Require the same wrapped
    expression and a fall-through guard, with no intervening redefinition.
    """
    info = InstructionInfoFactory()
    index = load.memory_index
    for j in reversed(range(len(trail))):
        move = trail[j]
        if not writes(info, move, index):
            continue
        if name(move) != 'movsxd' or move.op0_register != index or not Reg.is_gpr32(move.op1_register):
            return
        break
    else:
        return
    reg = Reg.full_register(move.op1_register)
    for k in reversed(range(j)):
        dec = trail[k]
        if writes(info, dec, reg):
            if name(dec) != 'dec' or dec.op0_register != move.op1_register:
                return
            break
    else:
        return
    for p in reversed(range(k)):
        lea = trail[p]
        if writes(info, lea, reg):
            return
        if (name(lea) != 'lea' or not Reg.is_gpr32(lea.op0_register)
                or lea.memory_base != reg or lea.memory_index or lea.memory_displacement != (1<<64)-1):
            continue
        # A predecessor entering at CMP would skip the LEA. A branch
        # into the suffix could skip the DEC or the sign extension.
        if any(v.flow_control==Flow.CONDITIONAL_BRANCH and lea.ip<v.near_branch_target<=load.ip
               for v in trail):
            return
        for q in range(p+1, k):
            cmp = trail[q]
            if writes(info, cmp, Reg.full_register(lea.op0_register)):
                break
            if name(cmp) == 'cmp' and cmp.op0_register == lea.op0_register:
                if limit := guard(trail, q, info):
                    return limit


def dispatch_base(block, info):
    """Recognize a separate signed-offset dispatch, not just an interior LEA."""
    for j, lea in enumerate(block):
        if name(lea) != 'lea' or not lea.is_ip_rel_memory_operand:
            continue
        base = lea.op0_register
        pc = lea.next_ip
        for k in range(j+1, min(j+9, len(block)-2)):
            load = block[k]
            if load.ip != pc or load.flow_control != Flow.NEXT or writes(info, load, base):
                break
            pc = load.next_ip
            if (name(load) != 'movsxd' or load.memory_base != base or load.memory_displacement
                    or not load.memory_index or load.memory_index_scale != 4 or size(load, 1) != 4):
                continue
            add, jump = block[k+1:k+3]
            if (add.ip == pc and name(add) == 'add' and add.op1_register == base
                    and add.op0_register == load.op0_register and jump.ip == add.next_ip
                    and name(jump) == 'jmp' and jump.op0_register == add.op0_register):
                yield lea.memory_displacement, jump.ip
            break


def adjacent_limit(pe, owner, pc, code, table, limit):
    """A mask supplies a ceiling only. Prove an independent object within it.

    The next function may not have been walked yet. Decode from a known
    unwind entry in the same code section, never from guessed byte offsets.
    """
    if not owner(pc) or pe.executable(table):
        return limit
    blocks = [list(code.values())]
    j = bisect_right(pe.starts, pc-pe.base)
    if j < len(pe.starts):
        r = pe.starts[j]
        if any(lo <= pc < pe.base+r < hi for lo, hi in pe.code):
            end = min(pe.unwind[r].end, r+96)
            block = []
            for i in Decoder(64, pe.buf[r:end], ip=pe.base+r):
                block.append(i)
                if i.flow_control != Flow.NEXT:
                    break
            blocks.append(block)
    info = InstructionInfoFactory()
    for block in blocks:
        for other, site in dispatch_base(block, info):
            delta = other-table
            if not 0 < delta < 4*limit or delta % 4 or site == pc:
                continue
            pe.span(table-pe.base, delta+4)
            # The neighboring first offset must resolve relative to its own
            # base, into the function that actually uses that table.
            if owner(site) and owner(other+pe.word(other-pe.base, 'i')) == owner(site):
                limit = delta//4
    return limit


def byte_bound(trail, load):
    """An index zero-extended from one byte needs no guard: it is below 256.

    A compiler drops the guard when every byte value has a case. The caller
    checks every table entry.
    """
    info = InstructionInfoFactory()
    for i in reversed(trail):
        if writes(info, i, load.memory_index):
            return 256 if name(i) == 'movzx' and size(i, 1) == 1 and Reg.size(i.op0_register) >= 4 else None


def copied(code, seen, a, b):
    """True if the function copies one register into the other outside the trail."""
    return any(name(i) in ('mov', 'movzx') and at not in seen
               and Reg.is_gpr(i.op0_register) and Reg.is_gpr(i.op1_register)
               and Reg.size(i.op0_register) >= 4
               and {Reg.full_register(i.op0_register), Reg.full_register(i.op1_register)} == {a, b}
               for at, i in code.items())


def related_bound(trail, load, code):
    """Bound an index whose relation to the guard starts before the trail.

    Number values forward from the start of the trail. An equal value is the
    guarded one. Two values from before the trail also count when the function
    copies one register into the other. The caller checks every table entry.
    """
    info = InstructionInfoFactory()
    regs, slots, best = {}, {}, None

    def value(r):
        r = Reg.full_register(r)
        return regs.get(r, ('in', r))

    for j, i in enumerate(trail):
        if (name(i) == 'cmp' and Reg.is_gpr(i.op0_register) and not R.AH <= i.op0_register <= R.BH
                and (limit := guard(trail, j, info)) is not None):
            best = value(i.op0_register), Reg.size(i.op0_register), limit
        stack = (name(i) == 'mov' and K.MEMORY in (i.op0_kind, i.op1_kind)
                 and i.memory_base == R.RSP and not i.memory_index and size(i, 0) == 8)
        moved = None
        if name(i) == 'mov' and Reg.is_gpr(i.op0_register) and Reg.size(i.op0_register) >= 4:
            if i.op1_kind == K.REGISTER and Reg.is_gpr(i.op1_register):
                moved = value(i.op1_register)
            elif stack:
                moved = slots.get(i.memory_displacement)
        if i.op0_kind == K.MEMORY:
            if stack:
                at = i.memory_displacement
                slots = {k: v for k, v in slots.items() if abs(k-at) >= 8}
                if Reg.is_gpr(i.op1_register):
                    slots[at] = value(i.op1_register)
            elif i.memory_base == R.RSP and name(i) not in ('cmp', 'test'):
                slots.clear()
        if i.flow_control in (Flow.CALL, Flow.INDIRECT_CALL) or writes(info, i, R.RSP):
            slots.clear()
        for r in list(VOLATILE)+[R.RBX, R.RBP, R.RSI, R.RDI, R.R12, R.R13, R.R14, R.R15]:
            if writes(info, i, r):
                regs[r] = moved if moved and Reg.full_register(i.op0_register) == r else ('at', j, r)
    if best is None:
        return
    known, width, limit = best
    index = value(load.memory_index)
    if known == index:
        if width >= 4 or known[0] == 'in':
            return limit
        i = trail[known[1]]
        return limit if (name(i) == 'movzx' and Reg.size(i.op0_register) >= 4
                         and size(i, 1) <= width) else None
    if known[0] == index[0] == 'in' and copied(code, {i.ip for i in trail}, known[1], index[1]):
        return limit
