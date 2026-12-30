"""Additional MSVC and Clang dispatch proofs, bounded by operands or unwind data."""
from bisect import bisect_right
from x64.decode import Flow, K, R, Reg, name, size
from .bounds import guard
from .noreturn import writes


def definition(seq, reg, info):
    return next((i for i in reversed(seq) if writes(info, i, reg)), None)


def enters(seq, start, end):
    return any(i.flow_control in (Flow.CONDITIONAL_BRANCH, Flow.UNCONDITIONAL_BRANCH)
               and start < i.near_branch_target <= end for i in seq)


def explicit_default(pe, owner, jump, seq, load, foreign):
    """A byte guard and the table can share a default at the unwind end."""
    if not owner(jump.ip) or len(seq)<4:
        return False
    cmp, edge, lea, ext = seq[-4:]
    end = pe.base+pe.unwind[pe.starts[bisect_right(pe.starts,jump.ip-pe.base)-1]].end
    return (foreign=={end} and not owner(end) and name(edge)=='ja' and edge.near_branch_target==end
            and name(cmp)=='cmp' and cmp.op0_register==ext.op1_register and Reg.is_gpr8(cmp.op0_register)
            and name(lea)=='lea' and lea.op0_register==load.memory_base
            and Reg.full_register(cmp.op0_register)!=lea.op0_register
            and name(ext)=='movzx' and Reg.full_register(ext.op0_register)==load.memory_index)


def boolean_pair(seq, load, info):
    """LEA combines two SETcc results (or one sign bit) into a two-bit key."""
    lea = definition(seq, load.memory_index, info)
    if not (lea and name(lea)=='lea' and Reg.is_gpr32(lea.op0_register)
            and Reg.is_gpr64(lea.memory_base) and Reg.is_gpr64(lea.memory_index)
            and lea.memory_base != lea.memory_index and lea.memory_index_scale==2
            and not lea.memory_displacement):
        return
    prior = seq[:seq.index(lea)]
    for reg in (lea.memory_base, lea.memory_index):
        bit = definition(prior, reg, info)
        if not bit:
            return
        start = bit
        if name(bit).startswith('set') and not R.AH <= bit.op0_register <= R.BH:
            start = definition(prior[:prior.index(bit)], reg, info)
            if not (start and name(start)=='xor' and Reg.size(start.op0_register)>=4
                    and start.op0_register==start.op1_register):
                return
        elif not (name(bit)=='shr' and bit.op0_register==reg and bit.op1_kind==K.IMMEDIATE8
                  and bit.immediate(1)==63):
            return
        if enters(seq, start.ip, load.ip):
            return
    return 4


def copied_limit(seq, load, info):
    """A second, tighter guard can compare a copy of the byte-map index."""
    if not seq:
        return
    m = seq[-1]
    if not (name(m)=='movzx' and size(m,1)==1 and Reg.is_gpr32(m.op0_register)
            and Reg.full_register(m.op0_register)==load.memory_index and m.memory_index_scale==1
            and load.memory_base in (m.memory_base,m.memory_index)):
        return
    src = m.memory_index if m.memory_base==load.memory_base else m.memory_base
    if not Reg.is_gpr64(src):
        return
    for j in reversed(range(len(seq)-1)):
        cmp = seq[j]
        if writes(info,cmp,src):
            break
        if name(cmp)!='cmp' or not Reg.is_gpr32(cmp.op0_register):
            continue
        copy = definition(seq[:j],Reg.full_register(cmp.op0_register),info)
        if (copy and name(copy)=='mov' and copy.op0_register==cmp.op0_register
                and Reg.is_gpr32(copy.op1_register) and Reg.full_register(copy.op1_register)==src
                and not enters(seq,copy.ip,load.ip)
                and not any(writes(info,i,src) for i in seq[seq.index(copy)+1:j])):
            return guard(seq,j,info)


def selected_indices(seq, load, info):
    """A nonvolatile register can carry a choice of two constants across calls."""
    sx = definition(seq,load.memory_index,info)
    if not sx or name(sx)!='movsxd' or not Reg.is_gpr32(sx.op1_register):
        return
    reg = Reg.full_register(sx.op1_register)
    prior = seq[:seq.index(sx)]
    select = definition(prior,reg,info)
    if not (select and name(select).startswith('cmov') and select.op0_register==sx.op1_register
            and Reg.is_gpr32(select.op1_register)):
        return
    values = set()
    for r in (select.op0_register,select.op1_register):
        i = definition(prior[:prior.index(select)],Reg.full_register(r),info)
        if not (i and name(i)=='mov' and i.op0_register==r and i.op1_kind==K.IMMEDIATE32
                and i.immediate(1)<65536 and not enters(seq,i.ip,load.ip)):
            return
        values.add(i.immediate(1))
    return values


def predecessor(seq, load, code, info):
    """One taken edge into a split dispatch. Reject joins and clobbers."""
    start = seq[0].ip if seq else load.ip
    reg = load.memory_index
    if any(writes(info,i,reg) or i.flow_control!=Flow.NEXT for i in seq):
        return
    preds = [i for i in code.values() if i.flow_control in
             (Flow.CONDITIONAL_BRANCH,Flow.UNCONDITIONAL_BRANCH)
             and start<=i.near_branch_target<=load.ip]
    if len(preds)!=1 or preds[0].near_branch_target!=start:
        return
    edge = preds[0]
    ends = {i.next_ip:i for i in code.values()}
    if start in ends and ends[start].flow_control in (Flow.NEXT,Flow.CONDITIONAL_BRANCH):
        return
    cmp = ends.get(edge.ip)
    if not cmp or edge.ip>=start:
        return
    if (name(edge) in ('jb','jbe') and name(cmp)=='cmp' and cmp.op0_register==reg
            and K.IMMEDIATE8<=cmp.op1_kind<=K.IMMEDIATE32TO64
            and not enters(code.values(),cmp.ip,edge.ip)):
        return cmp.immediate(1)+(name(edge)=='jbe')
    # CMP EAX, n / JA default / ... / CDQE / TEST / Jcc dispatch
    if reg!=R.RAX or edge.flow_control!=Flow.CONDITIONAL_BRANCH:
        return
    block = [edge]
    for _ in range(12):
        i = ends.get(block[0].ip)
        if not i:
            return
        if name(i)=='cmp' and i.op0_register==R.EAX:
            if (len(block)<3 or name(block[0]) not in ('ja','jae')
                    or not any(name(v)=='cdqe' for v in block)
                    or enters(code.values(),i.ip,edge.ip)):
                return
            return guard([i,*block],0,info)
        if (name(i)!='cdqe' and writes(info,i,reg)) or (
                i.flow_control!=Flow.NEXT and name(i) not in ('ja','jae')):
            return
        block.insert(0,i)


def inline_tail(pe, owner, jump, table):
    """An inline MSVC table may end exactly at its containing unwind row."""
    home = owner(table)
    if not home or home!=owner(jump.ip):
        return
    row = pe.starts[bisect_right(pe.starts,table-pe.base)-1]
    extent = pe.base+pe.unwind[row].end-table
    if 0<extent<=65536*4 and not extent%4:
        count = extent//4
        if all(owner(pe.base+pe.word(table-pe.base+4*j))==home for j in range(count)):
            return count


def signed_tail(pe, owner, jump, table, seq, load, info):
    """Use the complete signed-offset suffix of the dispatch's unwind row.

    Require a direct base, a 32-bit enum load or call result, and every word
    pointing back into this row. Never truncate on an invalid word.
    """
    if not owner(jump.ip) or table<=jump.next_ip or table%4 or load.memory_displacement:
        return
    row = pe.starts[bisect_right(pe.starts,jump.ip-pe.base)-1]
    end = pe.base+pe.unwind[row].end
    if not 8<=end-table<=4*65536 or (end-table)%4:
        return
    lea = definition(seq,load.memory_base,info)
    if not (lea and name(lea)=='lea' and lea.is_ip_rel_memory_operand
            and lea.memory_displacement==table):
        return
    reg = load.memory_index
    for j in reversed(range(len(seq))):
        i = seq[j]
        if not writes(info,i,reg):
            continue
        if i.flow_control==Flow.CALL and reg==R.RAX:
            break
        if name(i)!='mov' or not Reg.is_gpr32(i.op0_register):
            return
        if i.op1_kind==K.MEMORY:
            break
        if not Reg.is_gpr32(i.op1_register):
            return
        reg = Reg.full_register(i.op1_register)
    else:
        return
    if enters(seq,i.ip,load.ip):
        return
    try:
        pe.span(table-pe.base,end-table)
        if all(jump.next_ip<=table+pe.word(pos,'i')<table
               for pos in range(table-pe.base,end-pe.base,4)):
            return (end-table)//4
    except ValueError:
        return


def signed_base(pe, owner, jump, code, load, limit, remap):
    candidates = {i.memory_displacement for i in code.values() if name(i) == 'lea'
                  and i.op0_register == load.memory_base and i.is_ip_rel_memory_operand}
    if len(candidates)>1 and limit and limit<=65536 and remap is None and owner(jump.ip):
        # The same register can also hold unrelated callback addresses.
        # Require one complete table whose every target belongs to this
        # unwind range, without selecting a base by proximity.
        def local_table(addr):
            try:
                at = pe.span(addr+load.memory_displacement-pe.base, 4*limit)
                return all(owner(addr+pe.word(at+4*j,'i'))==owner(jump.ip) for j in range(limit))
            except ValueError:
                return False
        candidates = {addr for addr in candidates if local_table(addr)}
    if len(candidates)==1:
        return next(iter(candidates))


def joined_sign(f, seq, load, info):
    """OR a shifted sign bit with zero or twice a zero-extended SETcc.

    A dispatch can itself be a case of multiple earlier switches. Wait for
    their direct paths to drain before joining definitions. A missing origin,
    cycle, call clobber or unrecognized write invalidates the whole proof.
    """
    index = load.memory_index
    combine = definition(seq,index,info)
    if not (combine and name(combine)=='or' and Reg.is_gpr32(combine.op0_register)
            and Reg.is_gpr32(combine.op1_register) and combine.op0_register!=combine.op1_register):
        return
    prior = seq[:seq.index(combine)]
    shift = definition(prior,index,info)
    if not (shift and name(shift)=='shr' and shift.op0_register==combine.op0_register
            and shift.op1_kind==K.IMMEDIATE8 and shift.immediate(1)==31):
        return
    incoming = {}
    for pc,i in f.code.items():
        if i.flow_control in (Flow.NEXT, Flow.CONDITIONAL_BRANCH, Flow.CALL, Flow.INDIRECT_CALL):
            incoming.setdefault(i.next_ip,[]).append(i)
        if i.flow_control in (Flow.CONDITIONAL_BRANCH,Flow.UNCONDITIONAL_BRANCH):
            incoming.setdefault(i.near_branch_target,[]).append(i)
        for t in f.switches.get(pc,()):
            incoming.setdefault(t,[]).append(i)

    reg = Reg.full_register(combine.op1_register)
    entries = {f.start,*f.entries}
    budget = 256

    def sources(pc, stage=0):
        nonlocal budget
        if pc in entries or pc not in incoming:
            return
        values = set()
        for i in incoming[pc]:
            budget -= 1
            if budget<0 or i.ip>=pc:
                return
            if not writes(info,i,reg):
                arm = sources(i.ip,stage)
            elif (stage in (0,2) and name(i)=='xor' and i.op0_register==i.op1_register
                  and Reg.size(i.op0_register)>=4):
                arm = {0} if stage==0 else {0,2}
            elif (stage==0 and name(i)=='add' and i.op0_register==combine.op1_register
                  and i.op1_register==i.op0_register):
                arm = sources(i.ip,1)
            elif stage==1 and name(i).startswith('set') and not R.AH<=i.op0_register<=R.BH:
                arm = sources(i.ip,2)
            else:
                return
            if not arm:
                return
            values.update(arm)
        return values

    # Neither the shift nor the OR can be bypassed.
    zero = definition(prior[:prior.index(shift)],index,info)
    known_zero = (zero and name(zero)=='xor' and zero.op0_register==zero.op1_register
                  and Reg.size(zero.op0_register)>=4)
    first = zero if known_zero else shift
    for i in seq[seq.index(first)+1:]+[load]:
        if i.ip in entries or len(incoming.get(i.ip,()))!=1 or incoming[i.ip][0].next_ip!=i.ip:
            return
    high = sources(combine.ip)
    if high:
        return {v|bit for v in high for bit in ([0] if known_zero else [0,1])}
