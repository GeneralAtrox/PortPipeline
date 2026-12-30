"""Build restartable parts and their exact dispatch entry sets.
Nearest existing: w64_shards.py - packs already lifted C, after discovery.
"""
from winx64.discover import Function
from x64.lift import translate, Flow
from x64.decode import name as mnemonic, K
from x64.spin import spins


def partitions(f, cooperative=False):
    """Split a function into parts of 100 instructions, each with its outside entries."""
    if f.error:
        raise ValueError(f'{f.start:x} {f.error}')
    order = sorted(f.code)
    part = {a:j//100 for j,a in enumerate(order)}
    waits = set(spins(f.code))
    # A compute-only cycle must also return a grant to a suspended collector.
    for a,i in (f.code.items() if cooperative else ()):
        if i.flow_control in (Flow.CONDITIONAL_BRANCH, Flow.UNCONDITIONAL_BRANCH) and i.near_branch_target<=a:
            waits.add(a)
    incoming = {f.start, *f.entries, *(f.code[a].near_branch_target for a in waits)}
    for a,i in f.code.items():
        if i.flow_control in (Flow.CALL, Flow.INDIRECT_CALL) and a not in f.noreturn:
            incoming.add(i.next_ip)
        edges = list(f.switches.get(a, ()))
        if i.flow_control in (Flow.CONDITIONAL_BRANCH, Flow.UNCONDITIONAL_BRANCH):
            edges.append(i.near_branch_target)
        incoming.update(t for t in edges if part.get(t) != part[a])
    for j in range(0,len(order),100):
        addresses = order[j:j+100]
        entries = sorted(incoming.intersection(addresses) | {addresses[0]})
        yield Function(addresses[0], f.evidence, {a:f.code[a] for a in addresses},
                       {a:f.switches[a] for a in addresses if a in f.switches}, entries=entries,
                       spins=waits.intersection(addresses), data_stops=f.data_stops.intersection(addresses))


def faultable(i):
    if mnemonic(i) in ('lea','nop'):
        return False
    return (mnemonic(i) in ('div','idiv','push','pop','leave') or
            any(i.op_kind(k)>=K.MEMORY_SEG_SI for k in range(i.op_count)))


def prepared(f):
    for body in partitions(f, cooperative=True):
        # Both retry and a handler advancing RIP must be legal dispatch entries.
        faults = {a for a,i in body.code.items() if faultable(i)}
        if faults:
            resumes = {body.code[a].next_ip for a in faults}
            body.entries = sorted(set(body.entries) | faults | (body.code.keys() & resumes))
        yield body, faults


def chunks(f, leaves=None, static=None, effects=None, traffic=None):
    """Return to the dispatcher at calls and partition boundaries."""
    for body, faults in prepared(f):
        lines = translate(body, threaded=True, cache=not faults, arena=static is None and not faults,
                          leaves=leaves, safepoints=faults,
                          static=static, chain=static is not None, effects=effects, traffic=traffic).splitlines()
        lines[0] = lines[0].replace('void ','X64_PART ',1)
        yield body.entries, lines
