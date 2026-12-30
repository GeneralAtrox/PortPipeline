"""Checks for scheduled dispatches and dedicated chained RVA fragments."""
from x64.decode import name, Flow, K, R, Reg, size
from .noreturn import writes
from .bounds import guard


def padding_return(trail, pc):
    """Keep the return PC. Trap only if control actually runs into the table."""
    # 66 90 (XCHG AX,AX) is the two-byte alignment NOP. The restored
    # nonvolatile pair at a chained row end can precede it in place of RET.
    if (len(trail)>=3 and name(trail[-1])=='nop' and trail[-1].len==2
            and all(name(i)=='mov' and i.op0_register in (R.RDI,R.RBX)
                    and i.op1_kind==K.MEMORY and i.memory_base==R.RSP
                    and not i.memory_index for i in trail[-3:-1])):
        return True
    j = len(trail)
    while j and name(trail[j-1]) == 'nop':
        j -= 1
    return (0 < j < len(trail) and trail[j-1].flow_control in (Flow.CALL, Flow.INDIRECT_CALL)
            and pc-trail[j].ip <= 15 and pc % 4 == 0)


def scheduled_base(pe, trail, load, add, info):
    if name(load) != 'mov' or load.memory_base != add.op0_register:
        return False
    for i in reversed(trail[trail.index(load)+1:-1]):
        if writes(info, i, add.op1_register):
            return (name(i) == 'lea' and i.op0_register == add.op1_register
                    and i.is_ip_rel_memory_operand and i.memory_displacement == pe.base)
    return False


def repeated_sub(before, load, info):
    """Guard and reload of the same zero-extended byte minus a constant."""
    if len(before) < 7:
        return
    ext, sub, sx, remap = before[-4:]
    if not (name(ext)=='movzx' and Reg.is_gpr32(ext.op0_register)
            and Reg.is_gpr8(ext.op1_register) and name(sub)=='sub'
            and sub.op0_register==ext.op0_register and sub.op1_kind==K.IMMEDIATE8TO32
            and name(sx)=='movsxd' and sx.op1_register==sub.op0_register
            and name(remap)=='movzx' and remap.memory_index==sx.op0_register
            and remap.memory_base==load.memory_base and remap.memory_index_scale==1
            and Reg.full_register(remap.op0_register)==load.memory_index):
        return
    src = Reg.full_register(ext.op1_register)
    for j in range(len(before)-7,-1,-1):
        a,b,cmp = before[j:j+3]
        if writes(info,a,src):
            return
        if (name(a)=='movzx' and a.op1_register==ext.op1_register and Reg.is_gpr32(a.op0_register)
                and name(b)=='sub' and b.op0_register==a.op0_register and b.op1_kind==sub.op1_kind
                and b.immediate(1)==sub.immediate(1) and name(cmp)=='cmp'
                and cmp.op0_register==a.op0_register
                and not any(writes(info,i,src) for i in before[j+1:-4])
                and not any(i.flow_control==Flow.CONDITIONAL_BRANCH and a.ip<i.near_branch_target<=load.ip
                            for i in before)):
            return guard(before,j+2,info)


def chained_table(pe, owner, jump, table, before, load, info):
    """A separate chained row can consist entirely of a sparse enum table.

    Require a local base definition, first case immediately after the jump,
    all non-hole entries in earlier code of this owner and a repeated local
    case after any reserved slots. The emitted switch checks membership.
    """
    rva = table-pe.base
    row = pe.unwind.get(rva)
    home = owner(jump.ip)
    if (not row or not home or owner(table)!=home or table<=jump.next_ip
            or table%4 or (row.end-rva)%4 or not 8<=row.end-rva<=1024):
        return
    lea = next((i for i in reversed(before) if writes(info,i,load.memory_base)),None)
    if (not lea or name(lea)!='lea' or not lea.is_ip_rel_memory_operand
            or lea.memory_displacement!=pe.base or lea.op0_register!=load.memory_base):
        return
    index = next((i for i in reversed(before) if writes(info,i,load.memory_index)),None)
    if (not index or index.flow_control!=Flow.NEXT
            or Reg.full_register(index.op0_register)!=load.memory_index
            or Reg.size(index.op0_register)<4):
        return
    if name(index)=='movsxd':
        src = Reg.full_register(index.op1_register)
        dec = next((i for i in reversed(before[:before.index(index)]) if writes(info,i,src)),None)
        if (not dec or name(dec)!='dec' or dec.op0_register!=index.op1_register
                or not Reg.is_gpr32(dec.op0_register)):
            return
    elif name(index)!='movzx' or size(index,1)!=1:
        return
    words = [pe.word(r) for r in range(rva,row.end,4)]
    if pe.base+words[0]!=jump.next_ip or not words[-1]:
        return
    if 0 in words and (name(index)!='movsxd' or words[-1] not in words[:words.index(0)]):
        return
    targets = {pe.base+x for x in words if x}
    if len(targets)>=2 and all(jump.next_ip<=t<table and owner(t)==home and pe.executable(t) for t in targets):
        return targets, [(table,pe.base+row.end)]
