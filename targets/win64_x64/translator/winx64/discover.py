"""Evidence-ordered roots, recursive descent, bounded jump tables and tail edges."""
from collections import deque
from dataclasses import dataclass, field
from bisect import bisect_right
from iced_x86 import InstructionInfoFactory
from .noreturn import NoReturn, writes
from .pe import DENSE_LIMIT
from .bounds import index_bound, adjacent_limit, byte_bound, related_bound, decrement_bound
from .switches import computed_bound, constant_bound, inline_extent, table_shape
from .table_proof import chained_table, scheduled_base, repeated_sub, padding_return
from .dispatch_bounds import (boolean_pair, copied_limit, selected_indices,
                              predecessor, signed_tail, definition, explicit_default,
                              joined_sign, signed_base, inline_tail)
from .occupancy import SparseMarks
from .signed_dispatch import signed_dispatch
from .callbacks import valid_callback, record_uses, ctor_sentinels
from x64.decode import name, Flow, K, Reg, size, Decoder, Code


@dataclass
class Function:
    start: int
    evidence: str
    code: dict = field(default_factory=dict)
    switches: dict = field(default_factory=dict)
    error: str = ''
    entries: tuple = ()
    spins: set = field(default_factory=set)
    noreturn: frozenset = frozenset()
    data_stops: frozenset = frozenset()


def switch(pe, trail, jump, code, owner, boundary_checks=None, joined=None):
    """Only enumerate a guarded table, never scan for plausible addresses.

    Targets remain subject to a runtime membership check, even for remapped indexes.
    """
    if len(trail) < 2 or jump.op0_kind != K.REGISTER:
        return
    # Compilers schedule other work after computing the destination. It cannot
    # change the jump unless it writes that register. MSVC can also interleave
    # an XMM load with the image-base LEA.
    info = InstructionInfoFactory()
    scheduled = False
    while len(trail) >= 3 and not writes(info, trail[-1], jump.op0_register):
        scheduled |= name(trail[-1]) != "mov" or trail[-1].next_ip != jump.ip
        trail = trail[:-1]
    if len(trail)>=4 and name(trail[-2])=='movdqa' and name(trail[-3])=='lea':
        trail = trail[:-2]+trail[-1:]
    if len(trail) < 2:
        return
    add = trail[-1]
    # GCC and MSVC can add a temporary offset to the base register.
    # The adjacent load must define the other ADD operand, never the base.
    prev = trail[-2]
    into_base = (name(prev) in ('movsxd','mov') and prev.memory_base == jump.op0_register
                 and add.op1_kind == K.REGISTER and Reg.full_register(prev.op0_register) == add.op1_register
                 and add.op1_register != jump.op0_register)
    load = prev if into_base else next((v for v in reversed(trail[-14:-1]) if v.op0_register
                 and Reg.full_register(v.op0_register) == jump.op0_register), None)
    if load is None:
        return
    if (name(add) != 'add' or add.op0_register != jump.op0_register
            or name(load) not in ('movsxd', 'mov') or load.op1_kind != K.MEMORY
            or not load.memory_base
            or not load.memory_index or load.memory_index_scale != 4 or size(load, 1) != 4):
        return
    # MSVC may overwrite the table base with its RVA, then reload the
    # image base into the other ADD operand between the load and ADD.
    twin = False
    if not into_base and load.memory_base != add.op1_register:
        # The second LEA can also precede the destructive 32-bit load.
        if len(trail) < 3:
            return
        twin = prev is load
        if not twin and not scheduled_base(pe, trail, load, add, info):
            return
        if twin:
            reload = trail[-3]
            if (name(load) != 'mov' or name(reload) != 'lea'
                    or reload.op0_register != add.op1_register or not reload.is_ip_rel_memory_operand
                    or reload.memory_displacement != pe.base or load.memory_base != jump.op0_register):
                return
            first = definition(trail[:-2],load.memory_base,info)
            if (not first or name(first)!='lea' or first.op0_register!=load.memory_base
                    or not first.is_ip_rel_memory_operand or first.memory_displacement!=pe.base
                    or not owner(jump.ip)):
                return
    at = next(j for j, v in enumerate(trail) if v is load)
    before = trail[:at]
    limit, remap, masked = index_bound(before, load)
    signed = name(load) == 'movsxd'
    if not signed and remap is None and (limit is None or limit > 65536):
        limit = computed_bound(before, load)
    related = indices = None
    if remap is not None and (tight := copied_limit(before, load, info)):
        limit = min(limit, tight) if limit else tight
    if limit is None and remap is not None:
        limit = repeated_sub(before, load, info)
    if limit is remap is None:
        dec = decrement_bound(before, load) if owner(jump.ip) else None
        related = dec or related_bound(before, load, code)
        if related is None and (signed or scheduled or twin):
            related = byte_bound(before, load)
        if related is None and owner(jump.ip):
            if signed:
                related = boolean_pair(before,load,info)
                if related is None and joined:
                    indices = joined_sign(joined, before, load, info)
                    if not indices:
                        return
                    related = max(indices)+1
            else:
                related = predecessor(before,load,code,info)
        limit = related
    base = None
    for i in trail[at+1:-1]:
        if (i.flow_control!=Flow.NEXT or writes(info, i, jump.op0_register)
                or (load.memory_base == add.op1_register and writes(info, i, load.memory_base))):
            return
    for i in reversed(before):
        if writes(info, i, load.memory_base):
            if not signed and i.flow_control in (Flow.CALL, Flow.INDIRECT_CALL):
                break
            if (name(i) != 'lea' or i.op0_register != load.memory_base
                    or not i.is_ip_rel_memory_operand):
                return
            base = i.memory_displacement
            break
    if into_base and not signed and (base is None or not limit or not owner(jump.ip)):
        return
    if not signed:
        # MSVC can hoist the image base outside the dispatch block.
        if base is None:
            base = pe.base
        if base != pe.base:
            return
    if base is None:
        base = signed_base(pe, owner, jump, code, load, limit, remap)
        if base is None:
            return
    table = base+load.memory_displacement
    if signed and table%4:
        return
    data = []
    if signed and limit is None and remap is None:
        limit = signed_tail(pe,owner,jump,table,before,load,info)
    if not signed and remap is None and not twin and not scheduled and limit is None:
        proven = chained_table(pe, owner, jump, table, before, load, info)
        if proven:
            return proven
    if limit is None and not signed and not scheduled and remap is None:
        limit = inline_tail(pe, owner, jump, table)
    home = owner(jump.ip)
    shared = bool(home) and owner(table) == home
    if scheduled and limit is None and shared and not signed and remap is None:
        # Known indexes show that this is a table. Its own entries give the
        # size, since a loop can come back here with other indexes.
        known = constant_bound(before, load)
        if known:
            limit = inline_extent(pe, table, owner, jump.ip)
            if limit < known:
                return
    # MSVC can eliminate a byte selector's local guard. A remap directly
    # after an inline RVA table caps its size even without the source bound.
    if limit is None and not signed and not twin and not scheduled:
        ceiling = byte_bound(before, load)
        if ceiling:
            extent = inline_extent(pe, table, owner, jump.ip)
            if remap is not None and base+remap>table:
                extent = min(extent, (base+remap-table)//4)
            limit, remap = min(ceiling, extent or ceiling), None
            related = limit
        elif ((shared or bisect_right(pe.starts, table-pe.base) == bisect_right(pe.starts, jump.ip-pe.base))
              and remap is None and not any(name(i) == 'dec' for i in before)):
            limit = inline_extent(pe, table, owner, jump.ip)
    # Keep previously proven complete tables. Sparse constant selection is
    # a fallback when no independent object extent is available.
    if not limit and not signed and remap is None and owner(jump.ip):
        indices = selected_indices(before,load,info)
        if indices:
            related = limit = max(indices)+1
    if not limit or limit > 65536:
        return
    try:
        if remap is not None:
            pos = pe.span(base+remap-pe.base, limit)
            data.append((base+remap, base+remap+limit))
            limit = max(pe.buf[pos:pos+limit])+1
        if signed and masked and remap is None and base == table:
            limit = adjacent_limit(pe, owner, jump.ip, code, table, limit)
        pos = pe.span(table-pe.base, 4*limit)
        data.append((table, table+4*limit))
        targets = {base+pe.word(pos+4*j, 'i' if signed else 'I') for j in (indices or range(limit))}
    except ValueError:
        return
    if any(a <= t < b for a,b in data for t in targets):
        return
    if not all(pe.executable(t) for t in targets):
        return
    local = signed or scheduled or related or twin or into_base or len(trail)-at>5
    foreign = {t for t in targets if owner(t) != owner(jump.ip)} if local else set()
    if foreign and not (signed and explicit_default(pe, owner, jump, before, load, foreign)):
        # A foreign case is not a local switch. Still validate its address
        # against instruction interiors after all streamed owners settle.
        if signed and not related and boundary_checks is not None:
            boundary_checks.update(targets)
        return
    return targets, data


class Discovery:
    def __init__(self, pe, consume=None):
        self.pe = pe
        self.noreturn = NoReturn(pe)
        self.budget = None
        self.code_uses, self.data_uses = set(), set()
        self.functions = {}
        self.tables = set()
        self.switch_targets = set()
        self.queue = deque()
        self.starts = pe.starts
        self.fragments = {}
        self.calls = set()
        self.unrecovered = []
        for a, root in pe.owners.items():
            self.fragments.setdefault(pe.base+root, []).append(pe.base+a)
        for a, pads in pe.landings.items():
            self.fragments[pe.base+pe.owners[a]].extend(pe.base+x for x in sorted(pads))
        sentinels = set(ctor_sentinels(pe))
        for reason, values in [
            ('pdata', sorted(set(pe.owners.values()))),
            ('entry', [pe.entry]), ('export', pe.exports.values()),
            ('tls', pe.callbacks), ('cfg', pe.guard),
            ('dir64', (pe.word(r, 'Q')-pe.base for r in pe.relocs))]:
            for a in values:
                if isinstance(a, int) and a and not (reason == 'dir64' and a in sentinels):
                    self.seed(pe.base+a, reason)
        self.occupied = bytearray(len(pe.buf)) if len(pe.buf) <= DENSE_LIMIT else SparseMarks()
        self.drain(consume)

    def walk_queue(self, consume):
        while self.queue:
            f = self.queue.popleft()
            self.walk(f)
            record_uses(self, f.code)
            if consume:
                consume(f)
                self.functions[f.start] = Function(f.start, f.evidence, error=f.error)

    def drain(self, consume):
        self.walk_queue(consume)
        self.check_tables()

    def check_tables(self):
        pe, occupied = self.pe, self.occupied
        # Foreign owners can stop a walk before decoding a switch edge.
        for target in self.switch_targets:
            if occupied[target-pe.base] == 255:
                raise ValueError(f'incompatible instruction boundary at {target:x}')
        if any(occupied[k-pe.base] for k in self.tables):
            raise ValueError('code overlaps switch data')

    def callback(self, va):
        """Only admit LEA targets after strong roots and switch data settle."""
        pe = self.pe

        # Another leaf can end by jumping here, so its walk already holds these
        # bytes. An instruction start is still an entry, an interior is not.
        if (not pe.executable(va) or va in self.functions or self.owner(va) or va in self.tables
                or self.occupied[va-pe.base] == 255 or pe.buf[va-pe.base] == 0xcc or not valid_callback(self, va)):
            return False
        self.seed(va, 'lea')
        return True

    def owner(self, va):
        r = va-self.pe.base
        j = bisect_right(self.starts, r)-1
        if j >= 0:
            a = self.starts[j]
            if r < self.pe.unwind[a].end:
                return self.pe.base+self.pe.owners[a]

    def seed(self, va, reason):
        if self.pe.executable(va) and va not in self.tables:
            va = self.owner(va) or va
            if va not in self.functions:
                f = Function(va, reason)
                self.functions[va] = f
                self.queue.append(f)

    def publish(self, f, pc, result, pending):
        targets, spans = result
        for a,b in spans:
            self.tables.update(range(a,b))
        self.switch_targets.update(targets)
        f.switches[pc] = sorted(targets)
        pending.extend(sorted(targets))

    def walk(self, f):
        pe = self.pe
        pending = [f.start]
        fragments = deque(a for a in self.fragments.get(f.start, []) if a != f.start)
        f.entries = tuple(fragments)
        deferred = {}
        while pending or fragments or deferred:
            if not pending and not fragments:
                for pc, seq in deferred.items():
                    result = switch(pe,seq,f.code[pc],f.code,self.owner,self.switch_targets,f)
                    if not result:
                        result = signed_dispatch(pe,f,f.code[pc],self.owner)
                    if result:
                        self.publish(f,pc,result,pending)
                    else:
                        self.unrecovered.append(pc)
                deferred.clear()
                continue
            if not pending and fragments[0] in self.tables:
                fragments.popleft()
                continue
            pc = pending.pop() if pending else fragments.popleft()
            trail = []
            decoder = None
            while pc not in f.code:
                if pc in self.tables or not pe.executable(pc):
                    if (pc in self.tables and f.switches and self.owner(pc)==f.start
                            and padding_return(trail, pc)):
                        f.data_stops |= {trail[-1].ip}
                        break
                    f.error = 'noncode-edge'
                    break
                parent = self.owner(pc)
                if (parent and parent != f.start) or (pc != f.start and pc in self.functions):
                    break
                if self.budget is not None:
                    self.budget -= 1
                    if self.budget < 0 or pe.buf[pc-pe.base:pc-pe.base+2] == b'\0\0':
                        raise ValueError('unproven callback extent')
                if decoder is None or decoder.max_position-decoder.position < 15:
                    off = pc-pe.base
                    decoder = Decoder(64, pe.buf[off:off+256], ip=pc)
                i = decoder.decode()
                if i.code == Code.INVALID:
                    f.error = 'invalid-encoding'
                    break
                if not pe.executable(i.next_ip-1):
                    f.error = 'section-end'
                    break
                # Keep instruction starts and interiors distinct across streamed
                # roots. An off-section table can still branch into an operand.
                off = pc-pe.base
                if self.occupied[off] != i.len:
                    if any(self.occupied[off:off+i.len]):
                        raise ValueError(f'incompatible instruction boundary at {pc:x}')
                    self.occupied[off:off+i.len] = bytes([i.len])+b'\xff'*(i.len-1)
                f.code[pc] = i
                flow = i.flow_control
                if flow == Flow.CALL:
                    if self.budget is not None and (not pe.executable(i.near_branch_target)
                                                    or i.near_branch_target in self.tables):
                        raise ValueError('invalid tentative call')
                    self.calls.add(i.near_branch_target)
                    self.seed(i.near_branch_target, 'call')
                if flow in (Flow.CALL, Flow.INDIRECT_CALL) and self.noreturn.stops(i, f.start):
                    f.noreturn |= {pc}
                    break
                if flow in (Flow.CONDITIONAL_BRANCH, Flow.UNCONDITIONAL_BRANCH):
                    target = i.near_branch_target
                    if (flow == Flow.UNCONDITIONAL_BRANCH and parent and not self.owner(target)):
                        self.seed(target, 'tail')
                    pending.append(target)
                    if flow == Flow.UNCONDITIONAL_BRANCH:
                        break
                elif flow == Flow.INDIRECT_BRANCH:
                    result = switch(pe, trail[-64:], i, f.code, self.owner, self.switch_targets)
                    if result:
                        self.publish(f,pc,result,pending)
                    elif table_shape(trail, i):
                        if any(name(v) in ('or','movsxd') for v in trail[-12:]):
                            deferred[pc] = trail[-64:]
                        else:
                            self.unrecovered.append(pc)
                    break
                elif flow in (Flow.RETURN, Flow.INTERRUPT, Flow.EXCEPTION):
                    break
                trail.append(i)
                pc = i.next_ip
