"""Conservative register effects for restartable direct calls.

A grant may end after *any* call. Only kill inputs defined before the
first such exit. Partial writes, branches and vector aliases preserve the
old value unless proved otherwise. Unknown edges poison their ancestors.
"""
from collections import defaultdict, deque
from typing import NamedTuple

from iced_x86 import InstructionInfoFactory, OpAccess as A
from .decode import Flow, Reg, K, name, number
from .locals import plain, MOVES
from .vector_locals import vector_op


class Effects(NamedTuple):
    gpr_in: int
    gpr_mod: int
    xmm_in: int
    xmm_mod: int

    def merge(self, other):
        return Effects(*(a | b for a,b in zip(self,other)))


ALL = Effects(65535,65535,0xffffffff,0xffffffff)
INFO = InstructionInfoFactory()


def local(f):
    """Only known, observer-free operations can run with a partial CPU."""
    if f.error or f.entries or f.switches or f.noreturn or f.data_stops or not f.code:
        return ALL, ()
    linear = len(f.code)<=100 and min(f.code)==f.start
    before = linear
    reads = writes = vectors = changed = kills = 0
    calls = []
    for pc in sorted(f.code):
        i = f.code[pc]
        flow = i.flow_control
        if flow==Flow.RETURN:
            if name(i)!='ret':
                return ALL, ()
            before = False
        elif flow==Flow.CALL:
            calls.append(i.near_branch_target)
            before = False
        elif flow in (Flow.CONDITIONAL_BRANCH, Flow.UNCONDITIONAL_BRANCH):
            if i.near_branch_target not in f.code:
                return ALL, ()
            before = False
        elif flow!=Flow.NEXT or not (plain(i) or vector_op(i) or name(i)=='nop'
                or (name(i) in MOVES and i.op0_kind==K.REGISTER and Reg.is_gpr(i.op0_register)
                    and i.op1_kind==K.MEMORY and not i.has_lock_prefix)):
            return ALL, ()
        if flow not in (Flow.RETURN,Flow.UNCONDITIONAL_BRANCH) and i.next_ip not in f.code:
            return ALL, ()
        defined = 0
        for u in INFO.info(i).used_registers():
            r = u.register
            bit = 1 << number(r)
            if Reg.is_gpr(r):
                if u.access!=A.WRITE or Reg.size(r)<4:
                    reads |= bit & ~kills
                if u.access not in (A.READ,A.COND_READ):
                    writes |= bit
                    if before and u.access==A.WRITE and Reg.size(r)>=4:
                        defined |= bit
            elif Reg.is_xmm(r) or Reg.is_ymm(r) or Reg.is_zmm(r):
                # The low lane can merge and legacy SSE preserves upper lanes.
                vectors |= bit
                if u.access not in (A.READ,A.COND_READ):
                    changed |= bit
        kills |= defined
    return Effects(reads,writes,vectors,changed), tuple(calls)


def solve(graph):
    """Least fixed point over direct edges, including recursive components."""
    reverse = defaultdict(set)
    effects = {}
    for pc,(own,edges) in graph.items():
        effects[pc] = own
        for target in edges:
            reverse[target].add(pc)
    work = deque(graph)
    while work:
        pc = work.popleft()
        value = effects[pc]
        for target in graph[pc][1]:
            value = value.merge(effects.get(target,ALL))
        if value != effects[pc]:
            effects[pc] = value
            work.extend(reverse[pc])
    return effects


def partial(effects, load, store):
    """Caller-frame slots shared with the callee, flags always canonical."""
    def take(slots, gpr, xmm):
        return [line for index,line in slots if index is None or
                (1 << index) & (gpr | (xmm << 16))]
    return take(store,effects.gpr_in,effects.xmm_in), take(load,effects.gpr_mod,effects.xmm_mod)
