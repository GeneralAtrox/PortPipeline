"""Native iced-x86 decoder. Keep its typed operands through lifting, never parse assembly text."""
from iced_x86 import (Decoder, FlowControl as Flow, Mnemonic, OpKind as K,
                      Register as R, RegisterExt as Reg, MemorySizeExt, Code)

NAMES = {v: k.lower() for k, v in vars(Mnemonic).items() if k.isupper()}
REGS = {v: k.lower() for k, v in vars(R).items() if k.isupper()}
MASK = (1 << 64)-1


class Invalid(ValueError):
    pass


def decode(buf, offset=0, ip=0):
    if not 0 <= offset < len(buf):
        raise Invalid(hex(ip))
    i = Decoder(64, buf[offset:offset+15], ip=ip).decode()
    if i.code == Code.INVALID:
        raise Invalid(hex(ip))
    return i


def name(i):
    return NAMES[i.mnemonic]


def size(i, j):
    k = i.op_kind(j)
    if k == K.REGISTER:
        return Reg.size(i.op_register(j))
    if k == K.MEMORY:
        return MemorySizeExt.size(i.memory_size)
    return {K.IMMEDIATE8: 1, K.IMMEDIATE16: 2, K.IMMEDIATE32: 4}.get(k, 8)


def number(r):
    return Reg.number(Reg.full_register(r))


def disp(i):
    if i.is_ip_rel_memory_operand:
        return (i.memory_displacement-i.next_ip) & MASK
    return i.memory_displacement


def memory(i):
    """Canonical explicit address tuple. Ignore implicit DS and SS in long mode."""
    seg = i.memory_segment
    return (REGS[seg] if seg in (R.GS, R.FS) else None,
            REGS[i.memory_base] if i.memory_base else None,
            REGS[i.memory_index] if i.memory_index else None,
            i.memory_index_scale if i.memory_index else 1, disp(i))


def leaf_extent(buf, base, entry, available, known, limit=512):
    """Probe a weak code reference without publishing speculative CFG edges.

    Require a bounded leaf ending in returns or known tail dispatches. Reject
    embedded padding, branch-into-operand and overlap with strong evidence.
    """
    todo, starts, used = [entry], set(), set()
    exit_found = False
    while todo:
        pc = todo.pop()
        while pc not in starts:
            if known(pc):
                exit_found = True
                break
            if len(starts) >= limit or not available(pc):
                return False
            try:
                i = decode(buf, pc-base, pc)
            except Invalid:
                return False
            span = range(pc, i.next_ip)
            if any(a in used or not available(a) for a in span):
                return False
            if buf[pc-base:pc-base+2] == b'\0\0':
                return False
            starts.add(pc)
            used.update(span)
            flow = i.flow_control
            if flow == Flow.RETURN or flow == Flow.INDIRECT_BRANCH:
                exit_found = True
                break
            if flow in (Flow.CONDITIONAL_BRANCH, Flow.UNCONDITIONAL_BRANCH):
                todo.append(i.near_branch_target)
                if flow == Flow.UNCONDITIONAL_BRANCH:
                    break
            elif flow != Flow.NEXT:
                return False
            pc = i.next_ip
    return exit_found
