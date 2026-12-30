"""Table-relative MOVSXD dispatches with split guards and spilled indices."""
from collections import defaultdict
from iced_x86 import InstructionInfoFactory
from x64.decode import Flow, K, R, Reg, name, size
from .noreturn import writes, WRITES


def edges(f):
    pred = defaultdict(list)
    for i in f.code.values():
        if i.flow_control in (Flow.NEXT,Flow.CONDITIONAL_BRANCH,Flow.CALL,Flow.INDIRECT_CALL):
            pred[i.next_ip].append(i)
        if i.flow_control in (Flow.CONDITIONAL_BRANCH,Flow.UNCONDITIONAL_BRANCH):
            pred[i.near_branch_target].append(i)
        for target in f.switches.get(i.ip,()):
            pred[target].append(i)
    return pred


def stack_source(info,seq,load):
    """Recover a masked dword reloaded after other non-overlapping spills."""
    if (load.memory_segment in (R.GS,R.FS) or load.memory_base!=R.RSP or load.memory_index or size(load,1)!=4
            or not Reg.is_gpr32(load.op0_register)):
        return
    slot = load.memory_displacement
    if slot>65535:
        return
    for j in reversed(range(len(seq))):
        i = seq[j]
        if i.flow_control!=Flow.NEXT or writes(info,i,R.RSP):
            return
        for access in info.info(i).used_memory():
            if access.access not in WRITES:
                continue
            if (i.op0_kind!=K.MEMORY or i.memory_segment in (R.GS,R.FS) or i.memory_base!=R.RSP or i.memory_index or
                    i.memory_displacement>65535 or not size(i,0)):
                return
            pos = i.memory_displacement
            if pos>=slot+4 or pos+size(i,0)<=slot:
                continue
            if pos!=slot or size(i,0)!=4 or name(i)!='mov' or not Reg.is_gpr32(i.op1_register):
                return
            reg = Reg.full_register(i.op1_register)
            for prior in reversed(seq[:j]):
                if prior.flow_control!=Flow.NEXT:
                    return
                if writes(info,prior,reg):
                    if (name(prior)=='and' and prior.op0_register==i.op1_register and
                            K.IMMEDIATE8<=prior.op1_kind<=K.IMMEDIATE32TO64):
                        return prior.immediate(1)+1
                    return
            return


def definitions(pred,entries,info,pc,reg):
    """All reaching definitions, including loop backedges. Fail on unknown input."""
    work, seen, found = [pc], set(), {}
    while work:
        at = work.pop()
        if at in seen:
            continue
        if at in entries or not pred[at] or len(seen)>=2048:
            return []
        seen.add(at)
        for i in pred[at]:
            if writes(info,i,reg):
                found[i.ip] = i
            else:
                work.append(i.ip)
    return list(found.values())


def narrow(i,reg,n):
    if Reg.full_register(i.op0_register)!=reg or Reg.size(i.op0_register)<4:
        return False
    if n==4 and Reg.is_gpr32(i.op0_register) and name(i) in ('lea','mov','add','sub','and'):
        return True
    if name(i)=='movzx' and size(i,1)<=n:
        return True
    return (name(i)=='mov' and K.IMMEDIATE8<=i.op1_kind<=K.IMMEDIATE32TO64
            and i.immediate(1)<1<<(8*n))


def shifted(seq,info,index):
    """JA rejects the source dword before dispatch on a shifted copy."""
    if seq and name(seq[-1])=='lea' and not writes(info,seq[-1],index):
        seq = seq[:-1]
    if len(seq)<5:
        return
    shr,cmp,branch,mov = seq[-4:]
    if not (name(mov)=='mov' and Reg.is_gpr32(mov.op0_register)
            and Reg.full_register(mov.op0_register)==index and Reg.is_gpr32(mov.op1_register)
            and name(branch)=='ja' and branch.near_branch_target!=branch.next_ip
            and name(cmp)=='cmp' and Reg.is_gpr32(cmp.op0_register)
            and K.IMMEDIATE8<=cmp.op1_kind<=K.IMMEDIATE32TO64
            and name(shr)=='shr' and shr.op0_register==mov.op1_register and shr.op1_kind==K.IMMEDIATE8
            and shr.op0_register!=cmp.op0_register and 0<shr.immediate(1)<32):
        return
    for i in reversed(seq[:-4]):
        if i.flow_control!=Flow.NEXT or writes(info,i,Reg.full_register(cmp.op0_register)):
            return
        if writes(info,i,Reg.full_register(shr.op0_register)):
            if name(i)=='mov' and i.op0_register==shr.op0_register and i.op1_register==cmp.op0_register:
                return (cmp.immediate(1)>>shr.immediate(1))+1
            return


def adjacent(pe,f,seq,pred,entries,table):
    """Confirm a guarded inline table's physical extent independently of index aliases.

    A following unwind start or another RIP-relative table must delimit it
    exactly. Membership checks still apply to the computed destination.
    """
    if not pe.executable(table):
        return
    for i in reversed(seq):
        if name(i)=='ja' and i.next_ip!=i.near_branch_target:
            arms = [i]
            break
        if i.flow_control!=Flow.NEXT:
            return
    else:
        pc = seq[0].ip
        if pc in entries or not pred[pc]:
            return
        arms = pred[pc]
        if any(not ((name(i)=='ja' and i.next_ip==pc) or
                    (name(i)=='jbe' and i.near_branch_target==pc)) or
               i.next_ip==i.near_branch_target for i in arms):
            return
    limits = set()
    for branch in arms:
        at = branch.ip
        while at not in entries and len(pred[at])==1:
            i = pred[at][0]
            if i.next_ip!=at:
                return
            if name(i)=='cmp' and size(i,0)==1 and i.op1_kind==K.IMMEDIATE8:
                limits.add(i.immediate(1)+1)
                break
            if name(i)!='mov':
                return
            at = i.ip
        else:
            return
    if len(limits)!=1:
        return
    n = limits.pop()
    end = table+4*n
    if end-pe.base in pe.unwind:
        return n
    # A neighbouring table must itself feed a scaled signed load.
    for i in f.code.values():
        if name(i)=='lea' and i.is_ip_rel_memory_operand and i.memory_displacement==end:
            load = f.code.get(i.next_ip)
            if (load and name(load)=='movsxd' and load.memory_base==i.op0_register
                    and load.memory_index_scale==4 and load.memory_index and not load.memory_displacement):
                return n


def bounded(pred,entries,info,load):
    """Prove a direct upper bound on every incoming arm, including taken JBE."""
    budget = 160
    def arm(pc,reg,width,depth):
        nonlocal budget
        if pc in entries or not pred[pc] or depth>=20:
            return
        limits = []
        for i in pred[pc]:
            budget -= 1
            if budget<0:
                return
            if i.flow_control==Flow.CONDITIONAL_BRANCH:
                taken = i.near_branch_target==pc
                if i.next_ip==i.near_branch_target or name(i) not in (('jb','jbe') if taken else ('ja','jae')):
                    return
                at = i.ip
                for _ in range(5):
                    if at in entries or len(pred[at])!=1:
                        return
                    cmp = pred[at][0]
                    if cmp.next_ip!=at:
                        return
                    if name(cmp)=='cmp':
                        break
                    if name(cmp) not in ('mov','lea','nop') or writes(info,cmp,reg):
                        return
                    at = cmp.ip
                else:
                    return
                if (cmp.op0_kind!=K.REGISTER or Reg.full_register(cmp.op0_register)!=reg
                        or R.AH<=cmp.op0_register<=R.BH
                        or not K.IMMEDIATE8<=cmp.op1_kind<=K.IMMEDIATE32TO64):
                    return
                n = Reg.size(cmp.op0_register)
                if n<width:
                    sources = definitions(pred,entries,info,cmp.ip,reg)
                    if not sources or not all(narrow(i,reg,n) for i in sources):
                        return
                bound = cmp.immediate(1)+(name(i) in ('ja','jbe'))
            elif i.flow_control!=Flow.NEXT:
                return
            elif not writes(info,i,reg):
                bound = arm(i.ip,reg,width,depth+1)
            elif (name(i) in ('mov','movzx') and Reg.is_gpr(i.op1_register)
                  and Reg.size(i.op0_register)>=4 and Reg.full_register(i.op0_register)==reg
                  and not R.AH<=i.op1_register<=R.BH):
                bound = arm(i.ip,Reg.full_register(i.op1_register),min(width,Reg.size(i.op1_register)),depth+1)
            else:
                return
            if not bound:
                return
            limits.append(bound)
        return max(limits)
    return arm(load.ip,load.memory_index,8,0)


def signed_dispatch(pe,f,jump,owner):
    """Only publish a full, independently bounded table in one unwind owner."""
    home = owner(jump.ip)
    if not home or jump.op0_kind!=K.REGISTER:
        return
    info = InstructionInfoFactory()
    pred = edges(f)
    entries = {f.start,*f.entries}
    seq = []
    pc = jump.ip
    while pc not in entries and len(seq)<64 and len(pred[pc])==1:
        i = pred[pc][0]
        if i.next_ip!=pc or i.flow_control not in (Flow.NEXT,Flow.CONDITIONAL_BRANCH):
            break
        seq.insert(0,i)
        pc=i.ip
    dst = jump.op0_register
    add = next((i for i in reversed(seq) if writes(info,i,dst)),None)
    if not (add and name(add)=='add' and add.op0_register==dst and Reg.is_gpr64(add.op1_register)
            and add.op1_register!=dst):
        return
    idx = seq.index(add)
    if not idx:
        return
    load = seq[idx-1]
    if (name(load)!='movsxd' or load.op1_kind!=K.MEMORY or not load.memory_index
            or not Reg.is_gpr64(load.memory_index) or not Reg.is_gpr64(load.memory_base)
            or load.memory_segment in (R.GS,R.FS) or load.memory_index_scale!=4 or load.memory_displacement or size(load,1)!=4
            or load.op0_register not in (dst,add.op1_register)):
        return
    base = add.op1_register if load.op0_register==dst else dst
    prior = seq[:idx-1]
    sources = definitions(pred,entries,info,load.ip,load.memory_base)
    if len(sources)!=1:
        return
    lea = sources[0]
    if not (name(lea)=='lea' and lea.is_ip_rel_memory_operand and lea.op0_register==load.memory_base):
        return
    if base!=load.memory_base:
        copy = next((i for i in reversed(prior) if writes(info,i,base)),None)
        if not (copy and name(copy)=='mov' and copy.op0_register==base and
                copy.op1_register==load.memory_base and lea in prior and copy.ip>lea.ip):
            return
    table = lea.memory_displacement
    limit = bounded(pred,entries,info,load) or shifted(prior,info,load.memory_index)
    if not limit:
        source = next((i for i in reversed(prior) if writes(info,i,load.memory_index)),None)
        if source and name(source)=='mov' and source.op1_kind==K.MEMORY:
            limit = stack_source(info,prior[:prior.index(source)],source)
    if not limit and prior:
        limit = adjacent(pe,f,prior,pred,entries,table)
    if not limit or not 1<limit<=65536 or table%4:
        return
    try:
        pos = pe.span(table-pe.base,4*limit)
        targets = {table+pe.word(pos+4*j,'i') for j in range(limit)}
    except ValueError:
        return
    end = table+4*limit
    if any(table<=t<end or not pe.executable(t) or owner(t)!=home for t in targets):
        return
    return targets,[(table,end)]
