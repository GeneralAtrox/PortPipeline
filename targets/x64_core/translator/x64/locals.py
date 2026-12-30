"""Cache only explicit registers. No callbacks, implicit GPRs or traps in a region."""
from collections import Counter
import re

from iced_x86 import EncodingKind

from .decode import Flow, K, R, Reg, name, size
from .flags import OPS
from .vector_locals import MOVES as VECTOR_MOVES, packed_prefix, promote, vector_op
from .operands import address, read

PLAIN = set(OPS) | set('mov movsx movzx movsxd lea not bswap shl shr sar rol ror'.split())
MOVES = {'mov', 'movsx', 'movzx', 'movsxd'}
GPR = re.compile(r'c->r\[(\d+)\]')


def plain(i):
    if i.flow_control != Flow.NEXT or i.has_lock_prefix:
        return False
    m = name(i)
    return (m in PLAIN and (m == 'lea' or K.MEMORY not in (i.op0_kind, i.op1_kind)))


def localize(lines, *, loop=False):
    """The canonical operand emitter uses the same slot for AL/AH/AX/EAX/RAX."""
    refs = Counter(reg for line in lines for reg in GPR.findall(line))
    hot = [r for r, n in refs.items() if loop or n > 1]
    if not hot:
        return promote([],lines,[],loop)
    # Only these two forms can write explicit integer destinations.
    writes = set(re.findall(r'(?:&c->r\[(\d+)\]|c->r\[(\d+)\]=)', ' '.join(lines)))
    stores = [r for r in hot if (r,'') in writes or ('',r) in writes]
    init = ['u64 '+','.join(f'g{r}=c->r[{r}]' for r in hot)+';']
    flush = [' '.join(f'c->r[{r}]=g{r};' for r in stores)] if stores else []
    def slot(match):
        r = match[1]
        return 'g'+r if r in hot else match[0]
    return promote(init,[GPR.sub(slot,line) for line in lines],flush,loop)


def cached(lines):
    if len(lines) < 2:
        return lines
    init, body, flush = localize(lines)
    return ['{ '+' '.join(init), *body, *flush, '}'] if init else lines


def final_compare(seq, loop):
    """Only the exiting CMP is observable when no iteration reads status.
    A miss after a backedge must also expose that iteration's full flags.
    """
    i = seq[-1]
    cond = {'jb':'<', 'jae':'>=', 'je':'==', 'jne':'!=', 'ja':'>', 'jbe':'<='}.get(name(loop))
    if (not cond or name(i)!='cmp' or any(op.rflags_read for op in seq)
            or i.op0_kind!=K.REGISTER or i.op1_kind==K.MEMORY):
        return
    w = size(i,0)*8
    expr = f'(u{w}){read(i,0)}{cond}(u{w}){read(i,1)}'
    return GPR.sub(lambda match:'g'+match[1],expr)


def mask_guard(lines):
    return ' && (c->fp.mxcsr&0x1f80u)==0x1f80u' if any('xmx_enter' in s for s in lines) else ''


def window(seq, loop, emit):
    """Prove one stable base/index and a bounded, contiguous arena span.
    Only use the view when the target promises ordinary RAM with no observers.
    The first miss runs the canonical block with all prior iterations committed.
    """
    refs = {}
    changed = set()
    key = None
    store = False
    for i in seq:
        m = name(i)
        if plain(i) or (m == 'imul' and i.op_count == 2 and i.op1_kind == K.REGISTER):
            pass
        elif vector_op(i,checked=True):
            continue
        elif ((m in MOVES or (m.removeprefix('v') in VECTOR_MOVES and
              (i.op0_kind==K.MEMORY or i.op1_kind==K.MEMORY) and i.op_count==2 and
              i.encoding in (EncodingKind.LEGACY,EncodingKind.VEX)
              and not (Reg.is_mm(i.op0_register) or Reg.is_mm(i.op1_register)))) and not i.has_lock_prefix and
              K.MEMORY in (i.op0_kind, i.op1_kind)):
            if (i.memory_segment in (R.GS,R.FS) or not Reg.is_gpr64(i.memory_base)
                    or (i.memory_index and not Reg.is_gpr64(i.memory_index))):
                return
            pair = (i.memory_base, i.memory_index, i.memory_index_scale)
            if (key and pair != key) or changed.intersection(pair[:2]):
                return
            key = pair
            wr = i.op0_kind == K.MEMORY
            n = size(i, 0 if wr else 1)
            if n not in (1,2,4,8,16,32):
                return
            store |= wr
            refs[i.ip] = (i.memory_displacement, n, wr)
        else:
            return
        if i.op0_kind == K.REGISTER and Reg.is_gpr(i.op0_register) and m not in ('cmp','test'):
            changed.add(Reg.full_register(i.op0_register))
    if not refs and loop and any(vector_op(i,checked=True) for i in seq):
        init,body,flush = localize(emit(seq),loop=True)
        guard = mask_guard(body)
        return [f'if(!c->tick{guard}) {{',*init,'do {',*body,
                f'}} while(xcond(c,{loop.condition_code-1}));',*flush,f'goto F{loop.ip:x}; }}']
    if not refs or (not loop and (len(refs)<2 or key[0]!=R.RSP)):
        return
    lo = min(d for d,_,_ in refs.values())
    span = max(d+n for d,n,_ in refs.values())-lo
    if span > 4096:
        return
    base = next(address(i) for i in seq if i.ip in refs and i.memory_displacement == lo)
    lines = [f'u64 off={base}-view.origin;']
    for i, line in zip(seq, emit(seq), strict=True):
        if i.ip in refs:
            d,n,wr = refs[i.ip]
            op = 'write' if wr else 'read'
            token = f'x{op}(c,{address(i)},{n}'
            replacement = f'xram_{op}(ram+off+{d-lo},{n}'
            if n>=16:
                token = f'c->map(c,{address(i)},{n},{int(wr)})'
                replacement = f'(ram+off+{d-lo})'
            if line.count(token)!=1:
                return
            line = line.replace(token,replacement)
        if line:
            lines.append(line)
    init, body, flush = localize(lines, loop=loop)
    # C restrict is scoped to the proven region, never across tick/map/dispatch.
    def scoped(line):
        return re.sub(r'\bc\b','cpu',line)
    first,*ops = map(scoped,body)
    setup = ['{ X64Window view;', f'if(x64_window(c,&view){mask_guard(body)}) {{',
             'X64Cpu *X64_RESTRICT cpu=c; u8 *X64_RESTRICT ram=view.ram;',
             *map(scoped,init)]
    check = f'off<=view.length-{span}'
    if store:
        check += f' && (!view.dirty || (off&4095)<={4096-span})'
        ops.insert(0,'if(view.dirty) view.dirty[off>>12]=1;')
    if loop:
        compare = final_compare(seq,loop)
        setup += ['int done=-1; for(;;) {',first,f'if(!({check})) break;']
        if compare:
            setup.extend(packed_prefix(seq,loop))
        test = compare or f'xcond(cpu,{loop.condition_code-1})'
        end = [f'done=!({test}); if(done) break;', '}']
        if compare:
            end.append('if(done>=0) '+ops.pop())
        if flush:
            end.extend(['if(done>=0) {',*map(scoped,flush),'}'])
        end.append(f'if(done==1) goto F{loop.ip:x};')
    else:
        setup += [first,f'if({check}) {{']
        end = [*map(scoped,flush),f'goto F{seq[-1].ip:x}; }}']
    return [*setup,*ops,*end,'} }']


def windows(code, ordered, blocks, emit):
    """Candidate single-block backedges and straight-line stack traffic."""
    starts, ends = {}, set()
    seq = []
    def finish(loop=None):
        if 2 <= len(seq) <= 24 and (loop or sum(i.memory_base==R.RSP for i in seq)>=2):
            lines = window(seq,loop,emit)
            if lines:
                starts[seq[0].ip] = lines
                ends.add((loop or seq[-1]).ip)
        seq.clear()
    for pc in ordered:
        i = code[pc]
        if seq and (pc in blocks or pc!=seq[-1].next_ip):
            finish()
        if i.flow_control != Flow.NEXT:
            back = (seq and i.flow_control==Flow.CONDITIONAL_BRANCH and i.condition_code
                    and i.near_branch_target==seq[0].ip)
            finish(i if back else None)
        else:
            seq.append(i)
    finish()
    return starts, ends
