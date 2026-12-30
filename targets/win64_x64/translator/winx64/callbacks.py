"""Keep weak address-taking evidence separate from committed discovery."""
from collections import ChainMap, deque
from copy import copy
from iced_x86 import InstructionInfoFactory
from x64.decode import Flow, Reg, name
from .noreturn import writes


def record_uses(d, code):
    """Follow LEA register uses before streamed code is dropped."""
    for lea in code.values():
        if not lea.is_ip_rel_memory_operand or name(lea) != 'lea':
            continue
        va = lea.memory_displacement
        if not d.pe.executable(va) or va in d.functions or d.owner(va):
            continue
        aliases = {Reg.full_register(lea.op0_register)}
        info = InstructionInfoFactory()
        pc = lea.next_ip
        for _ in range(128):
            i = code.get(pc)
            if i is None or not aliases:
                break
            if i.flow_control in (Flow.INDIRECT_BRANCH, Flow.INDIRECT_CALL) and i.op0_register in aliases:
                d.code_uses.add(va)
                break
            if i.memory_base in aliases or i.memory_index in aliases:
                # Multi-byte NOPs have a memory-shaped operand but perform no
                # read. Such padding often follows a callback pointer spill.
                if info.info(i).used_memory() or (name(i) == 'lea' and i.memory_index):
                    d.data_uses.add(va)
                    break
            # A copy or address calculation is not itself a memory access.
            copy_reg = (name(i) == 'mov' and i.op1_register in aliases)
            offset = (name(i) == 'add' and (i.op0_register in aliases or i.op1_register in aliases))
            aliases = {reg for reg in aliases if not writes(info, i, reg)}
            if (copy_reg or offset) and Reg.is_gpr64(i.op0_register):
                aliases.add(i.op0_register)
            if i.flow_control in (Flow.RETURN, Flow.INDIRECT_BRANCH, Flow.INTERRUPT, Flow.EXCEPTION):
                break
            pc = i.near_branch_target if i.flow_control == Flow.UNCONDITIONAL_BRANCH else i.next_ip


class TentativeMarks:
    def __init__(self, committed):
        self.committed = committed
        self.marks = {}

    def __getitem__(self, key):
        if isinstance(key, int):
            return self.marks.get(key, self.committed[key])
        return bytes(self[k] for k in range(key.start, key.stop))

    def __setitem__(self, key, data):
        self.marks.update(enumerate(data, key.start))


class TentativeTables(set):
    def __init__(self, committed):
        super().__init__()
        self.committed = committed

    def __contains__(self, va):
        return va in self.committed or super().__contains__(va)


def valid_callback(d, va):
    """Use the real walker, with private marks, call closure and switch data."""
    if va in d.data_uses and va not in d.code_uses:
        return False
    probe = copy(d)
    probe.functions = ChainMap({}, d.functions)
    probe.noreturn = copy(d.noreturn)
    probe.noreturn.cache = ChainMap({}, d.noreturn.cache)
    probe.queue = deque()
    probe.tables = TentativeTables(d.tables)
    probe.occupied = TentativeMarks(d.occupied)
    probe.switch_targets, probe.calls = set(), set()
    probe.budget = 512
    probe.seed(va, 'lea')
    try:
        while probe.queue:
            f = probe.queue.popleft()
            probe.walk(f)
            if f.error or not f.code:
                return False
            # A weak reference needs an actual exit or a known transfer.
            if not any(i.flow_control in (Flow.RETURN, Flow.INDIRECT_BRANCH)
                       or i.ip in f.noreturn
                       # CALL next / POP obtains RIP. The new entry is
                       # validated independently by this same probe queue.
                       or (i.flow_control == Flow.CALL and i.near_branch_target == i.next_ip
                           and i.next_ip in probe.functions)
                       or (i.flow_control in (Flow.NEXT, Flow.CALL, Flow.INDIRECT_CALL, Flow.CONDITIONAL_BRANCH)
                           and i.next_ip in d.functions)
                       or (i.flow_control == Flow.UNCONDITIONAL_BRANCH
                           and i.near_branch_target in d.functions) for i in f.code.values()):
                return False
        probe.check_tables()
    except ValueError:
        return False
    return True


def ctor_sentinels(pe):
    """MinGW .text ends with counted-by-terminator __CTOR_LIST__/__DTOR_LIST__."""
    slots = set(pe.relocs)
    for lo, hi in pe.code:
        end = hi-pe.base
        # Require two complete lists, independent relocation evidence,
        # and only section padding following the second terminator.
        last = end
        while last > lo-pe.base:
            pos = max(lo-pe.base, last-(1 << 20))
            tail = pe.buf[pos:last].rstrip(bytes(1))
            last = pos+len(tail)
            if tail:
                break
        if last < lo-pe.base+24 or last % 8 or last+8 > end or pe.buf[last-8:last] != b'\xff'*8:
            continue
        start = last-24
        if pe.word(last-16, 'Q'):
            continue
        if start not in slots:
            # Two empty lists have no relocated element. Require independent
            # pointers to both the ctor head and dtor cursor, outside .text.
            if pe.word(start,'Q') != (1 << 64)-1:
                continue
            targets = {pe.word(r,'Q')-pe.base for r in slots if not pe.executable(pe.base+r)}
            if start not in targets or last not in targets:
                continue
        while start in slots and pe.executable(pe.word(start, 'Q')):
            start -= 8
        if start >= lo-pe.base and pe.word(start, 'Q') == (1 << 64)-1:
            yield start
            yield last-8
            yield last  # empty destructor list terminator
