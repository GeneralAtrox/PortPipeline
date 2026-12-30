"""Ordered module walks, including EH, weak callbacks and disconnected fragments.
Nearest existing: winx64.discover - walks strong roots, without port dispatch closure.
"""
from bisect import bisect_left
from collections import ChainMap, deque
from copy import copy

from winx64.callbacks import TentativeMarks, TentativeTables, ctor_sentinels
from winx64.discover import Discovery, Function
from winx64.eh import fh4
from x64.decode import name as mnemonic, Flow
from w64_parts import prepared, faultable


class Census(Discovery):
    """Walk expanded FH4 owners in emission order. Count pre-expansion roots separately."""

    def __init__(self, pe, consume, changed):
        self.changed = changed
        self.edges = {}
        self.initial = self.tracking = None
        super().__init__(pe, consume)
        if changed:
            self.original = set(self.initial)
            self.original_calls = set()
            pending = list(self.initial)
            while pending:
                children, calls = self.edges[pending.pop()]
                self.original_calls.update(calls)
                for pc in children - self.original:
                    if pc not in self.functions:
                        raise ValueError('lost original root after FH4 expansion')
                    self.original.add(pc)
                    pending.append(pc)
            self.edges.clear()
            self.changed = None
        else:
            self.original = set(self.functions)
            self.original_calls = self.calls.copy()

    def walk_queue(self, consume):
        if self.changed and self.initial is None:
            self.initial = tuple(self.functions)
        super().walk_queue(consume)

    def seed(self, va, reason):
        if self.tracking is not None and self.pe.executable(va) and va not in self.tables:
            children, calls = self.tracking
            children.add(self.owner(va) or va)
            if reason == 'call':
                calls.add(va)
        super().seed(va, reason)

    def walk(self, f):
        if not self.changed:
            return super().walk(f)
        # Only owners with new catch continuations need a separate old edge
        # set. Isolate that walk just like a tentative callback probe.
        self.tracking = set(), set()
        if f.start in self.changed:
            probe = copy(self)
            probe.fragments = self.changed
            probe.functions = ChainMap({}, self.functions)
            probe.queue = deque()
            probe.tables = TentativeTables(self.tables)
            probe.occupied = TentativeMarks(self.occupied)
            probe.calls, probe.switch_targets, probe.unrecovered = set(), set(), []
            Discovery.walk(probe, Function(f.start, f.evidence))
            self.edges[f.start] = probe.tracking
            self.tracking = None
        super().walk(f)
        if self.tracking is not None:
            self.edges[f.start] = self.tracking
            self.tracking = None


def continuations(p, required):
    actions, updates = set(), {}
    for a, h in p.handlers.items():
        if h.kind != 'fh4':
            continue
        dests = set()
        fh4(p, p.word(p.handler_data[a]), a, dests, actions)
        actions.update(h.entries)
        for dest in dests:
            if not p.executable(p.base+dest):
                raise ValueError('invalid FH4 continuation')
            required.add(p.base+dest)
            if dest not in p.landings.get(a, ()):
                updates.setdefault(a, set()).add(dest)
    owners = {p.owners[a] for a in updates}
    changed = {p.base+r: [] for r in owners}
    if owners:
        for a, root in p.owners.items():
            if root in owners:
                changed[p.base+root].append(p.base+a)
        for a, pads in p.landings.items():
            if p.owners[a] in owners:
                changed[p.base+p.owners[a]].extend(p.base+x for x in sorted(pads))
        for a, pads in updates.items():
            p.landings[a].update(pads)
    return actions, changed


def discover(p, save):
    required = {p.base+r for r in p.callbacks}
    sentinels = set(ctor_sentinels(p))
    required.update(p.word(at,'Q') for at in p.relocs
                    if p.word(at,'Q')-p.base not in sentinels and p.executable(p.word(at,'Q')))
    actions, changed = continuations(p, required)
    barriers = {a for h in p.handlers.values() for a in h.entries}
    barriers.update(p.landings)
    barriers.update(actions)
    barriers.update(a for dests in p.landings.values() for a in dests)
    unwind = sorted(p.unwind)
    unwind_end = []
    for start in unwind:
        unwind_end.append(max(unwind_end[-1] if unwind_end else 0,p.unwind[start].end))
    immutable = [((s.start+4095)&~4095,s.end&~4095) for s in p.sections
                 if s.flags&0xe0000000==0x60000000]
    table, addressed = set(), set()
    strong = True

    def eligible(f):
        if f.error or not f.code or f.entries or f.data_stops:
            return False
        start = f.start-p.base
        if start in p.unwind or start in barriers or min(f.code)!=f.start:
            return False
        end = f.code[max(f.code)].next_ip-p.base
        j = bisect_left(unwind,end)-1
        return (not (j>=0 and unwind_end[j]>start) and
                any(lo<=start and end<=hi for lo,hi in immutable) and
                not any(map(faultable,f.code.values())))

    def consume(f):
        addressed.update(i.memory_displacement for i in f.code.values()
                         if i.is_ip_rel_memory_operand and mnemonic(i)=='lea'
                         and p.executable(i.memory_displacement))
        required.add(f.start)
        required.update(i.next_ip for i in f.code.values()
                        if i.flow_control in (Flow.CALL,Flow.INDIRECT_CALL) and i.ip not in f.noreturn)
        for body, _ in prepared(f):
            table.update(body.entries)
        save(f, strong and eligible(f))

    discovery = Census(p, consume, changed)
    strong = False
    roots = len(discovery.original)
    for r in sorted(actions):
        if p.base+r not in table:
            discovery.seed(p.base+r,'fh4')
        required.add(p.base+r)
    discovery.drain(consume)
    before = len(discovery.functions)
    save(None, False)  # Preserve the shard boundary before callback waves.
    while True:
        while addressed:
            candidates = sorted(addressed)
            addressed.clear()
            for va in candidates:
                if va not in table and discovery.callback(va):
                    required.add(va)
                    discovery.walk_queue(consume)
        discovery.drain(consume)
        required.update(discovery.calls)
        owners = set()
        for pc in sorted(required.difference(table)):
            owner = discovery.owner(pc)
            if (owner in discovery.functions and p.executable(pc)
                    and pc not in discovery.tables and not discovery.occupied[pc-p.base]):
                discovery.fragments[owner].append(pc)
                owners.add(owner)
        if not owners:
            break
        for owner in sorted(owners):
            discovery.queue.append(Function(owner,'fragment'))
        discovery.drain(consume)
    return dict(functions=roots, eh_extra=before-roots, lea_extra=len(discovery.functions)-before,
                unrecovered=sorted(map(hex,set(discovery.unrecovered)))), required, discovery
