"""Backward status-bit liveness over the emitted control flow. Never move flag state past a possible observer."""
from iced_x86 import RflagsBits as F
from .decode import Flow, K, name, number, size
from .vector_locals import vector_op
from .operands import read, write

STATUS = F.CF | F.PF | F.AF | F.ZF | F.SF | F.OF
OPS = {'add': '+', 'sub': '-', 'adc': '+', 'sbb': '-', 'xor': '^', 'and': '&',
       'or': '|', 'inc': '+', 'dec': '-', 'neg': '-', 'cmp': '-', 'test': '&'}
SAFE = set(('mov movsx movzx movsxd lea nop bswap not xchg cdqe cwde cbw cqo cdq cwd '
            'lahf sahf adcx adox clc stc cmc cld std rcl rcr rol ror shl shr sar '
            'bt btc bts btr').split())


BITS = ((F.CF,1),(F.PF,4),(F.AF,16),(F.ZF,64),(F.SF,128),(F.OF,2048))


def dead_flags(code, ordered, blocks, *, checked=False, spins=()):
    """Solve IN = reads | (union(successor IN) - kills) to a fixed point.

    Each instruction is a CFG node. Framed code cannot tick at labels.
    Other emitters must expose all flags to the callback before a label.
    A spin edge exits the part even when its target is a local label.
    """
    preds = {}
    incoming = {}
    outgoing = {}
    kills = {}
    candidates = {}
    for pc in ordered:
        i = code[pc]
        m = name(i)
        flow = i.flow_control
        targets = (i.next_ip,)
        kill = 0
        read_bits = i.rflags_read & STATUS
        if flow in (Flow.UNCONDITIONAL_BRANCH, Flow.CONDITIONAL_BRANCH):
            targets = (i.near_branch_target,)
            if flow == Flow.CONDITIONAL_BRANCH:
                targets += (i.next_ip,)
        elif checked and m == 'imul' and i.op_count == 2 and i.op1_kind == K.REGISTER:
            # Only replace the low product if *all* status bits die.
            candidates[pc] = None
        elif (flow != Flow.NEXT or i.has_lock_prefix or
              (not checked and m != 'lea' and K.MEMORY in (i.op0_kind, i.op1_kind, i.op2_kind)) or
              (m not in OPS and m not in SAFE and not m.startswith(('set', 'cmov'))
               and not vector_op(i, checked=checked))):
            targets = ()
            read_bits = STATUS
        elif m in OPS:
            # xalu also clears the architecturally undefined logical AF.
            kill = STATUS & ~F.CF if m in ('inc', 'dec') else STATUS
            candidates[pc] = kill
        elif m in ('adcx', 'adox', 'clc', 'stc', 'cmc', 'sahf', 'bt', 'btc', 'bts', 'btr'):
            kill = i.rflags_written | i.rflags_cleared | i.rflags_set
        # Variable shifts/rotates may have count zero. Keep all old bits.
        out = 0
        for target in targets:
            if target not in code or pc in spins or (not checked and target in blocks):
                out = STATUS
            else:
                preds.setdefault(target, []).append(pc)
        kills[pc] = kill
        outgoing[pc] = out
        incoming[pc] = read_bits | (out & ~kill)

    work = [pc for pc in ordered if incoming[pc]]
    while work:
        pc = work.pop()
        for prev in preds.get(pc, ()):
            outgoing[prev] |= incoming[pc]
            extra = incoming[pc] & ~kills[prev] & ~incoming[prev]
            if extra:
                incoming[prev] |= extra
                work.append(prev)

    dead = {}
    for pc, kill in candidates.items():
        live = outgoing[pc]
        if kill is None:
            if not live:
                dead[pc] = 0
        elif live & kill != kill:
            dead[pc] = sum(bit for flag,bit in BITS if flag & live & kill)
    return dead


def result_only(i):
    m = name(i)
    if m in ('cmp', 'test'):
        return ''
    a = read(i, 0)
    b = '1' if m in ('inc', 'dec') else a if m == 'neg' else read(i, 1)
    if m == 'neg':
        a = '0ull'
    if m == 'imul':
        return write(i, 0, f'{a}*{b}')
    carry = OPS[m]+'(c->flags&CF)' if m in ('adc', 'sbb') else ''
    expr = f'{a}{OPS[m]}{b}{carry}'
    if size(i, 0) >= 4:
        return f'c->r[{number(i.op0_register)}]=(u{8*size(i,0)})({expr});'
    return write(i, 0, expr)
