"""Emit direct C11 per function. Refuse unsupported forms before publishing a body."""
from iced_x86 import Code, EncodingKind
from .evex import evex, extension, SHA, MASK
from .decode import name, Flow, K, R, Reg, size
from .operands import read, write, lit, address, Refusal
from .simd import simd, x87
from .packed import mmx
from .vector_locals import vector_op
from .locals import cached, plain, windows
from .flags import dead_flags, result_only
from .frame import frame, fuse, capture
from .bits import modern, MODERN, string_op, stack_op
from .vector import vector, EXTENDED

ALU = set('add adc sub sbb and or xor inc dec neg not xchg cmpxchg xadd shl shr sar rol ror '
          'bt bts btr btc cmp test'.split())

# Win64 user selectors. FS/GS linear bases are independent of these values.
SELECTORS = {R.CS: 0x33, R.SS: 0x2b, R.DS: 0x2b, R.ES: 0x2b, R.FS: 0x53, R.GS: 0x2b}


def alu(i, m, live=None):
    w = size(i, 0)*8
    op = 'X_'+{'cmp': 'sub', 'test': 'and'}.get(m, m).upper()
    if m in ('rol','ror') and i.op1_kind == K.IMMEDIATE8 and (i.immediate8 & (63 if w==64 else 31)) > 1:
        op += 'I'
    b = read(i, 1) if i.op_count > 1 else '0'
    memory = i.op0_kind == K.MEMORY
    if m == 'xchg' and i.op1_kind == K.MEMORY:
        return write(i, 0, f'xlocked(c,X_XCHG,{w},{address(i)},{read(i,0)})')
    lines = [f'u64 b={b};']
    if memory:
        addr = address(i)
        if m.startswith('bt') and i.op1_kind == K.REGISTER:
            addr += f'+(u64)((s{w})b >> {w.bit_length()-1})*{w//8}'
        lines.append(f'u64 a={addr};')
    transfer = m in ('xchg', 'cmpxchg', 'xadd')
    if i.has_lock_prefix or (memory and m == 'xchg'):
        if not memory:
            raise Refusal('lock')
        lines.append(('u64 old=' if transfer else '')+f'xlocked(c,{op},{w},a,b);')
    else:
        src = f'xread(c,a,{w//8})' if memory else read(i, 0)
        lines.append(f'u64 old={src};')
        v = (f'xalu(c,{op},{w},old,b)' if live is None else
             f'xalu_live(c,{op},{w},old,b,{live})')
        if m in ('cmp', 'test', 'bt'):
            lines.append(v+';')
        elif m == 'cmpxchg' and not memory:
            lines.append(f'u64 v={v}; if(c->flags & ZF) '+write(i, 0, 'v'))
        elif m in ('xadd', 'xchg'):
            lines.extend([f'u64 v={v};', write(i, 1, 'old'), write(i, 0, 'v', 'a')])
            return ' '.join(lines)
        else:
            lines.append(write(i, 0, v, 'a'))
    if m == 'cmpxchg':
        lines.append(f'if(!(c->flags & ZF)) xput(&c->rax,{w},0,old);')
    elif transfer:
        lines.append(write(i, 1, 'old'))
    return ' '.join(lines)


def operation(i):
    m = name(i)
    if m in SHA or m in MASK:
        return extension(i, m)
    if m == 'ffree':
        return f'c->fp.fempty|=1u<<((c->fp.ftop+{Reg.number(i.op0_register)})&7);'
    if m == 'vpdpbusd' or (i.encoding == EncodingKind.EVEX and m not in ('vpmullq', 'vpsraq')):
        return evex(i, m)
    if m in ('nop', 'pause', 'prefetcht0', 'prefetcht1', 'prefetcht2', 'prefetchnta', 'prefetchw', 'endbr64'):
        return '(void)c;'
    if m in ('rdsspq', 'rdsspd', 'umonitor', 'monitorx', 'mwaitx'):
        return '(void)c;'  # CET disabled, waits always wake immediately
    if m in ('umwait', 'tpause'):
        return 'xflags(c,STATUS,0);'
    if m in ('rdtsc', 'rdtscp'):
        # A single virtual processor, TSC_AUX = 0.
        return 'c->tsc+=100; c->rax=(u32)c->tsc; c->rdx=c->tsc>>32;' + (
            ' c->rcx=0;' if m == 'rdtscp' else '')
    if m in ('rdrand', 'rdseed'):
        # Replayable success model only. Neither feature is advertised by CPUID.
        return ('c->rng=c->rng*6364136223846793005ull+1442695040888963407ull; '
                'xflags(c,STATUS,CF); '+write(i,0,'c->rng'))
    if i.is_string_instruction and m.startswith(('movs','lods','stos','cmps','scas')):
        return string_op(i,m)
    if m in ('pushf','popf','pushfq','popfq','enter','leave'):
        return stack_op(i,m)
    if m == 'xlatb':
        seg = {R.FS:'c->fs_base+',R.GS:'c->gs_base+'}.get(i.segment_prefix,'')
        cast = '(u32)' if i.memory_base==R.EBX else ''
        return f'xput(&c->rax,8,0,xread(c,{seg}{cast}(c->rbx+(u8)c->rax),1));'
    if m in ('adcx', 'adox'):
        bit = 'CF' if m == 'adcx' else 'OF'
        w = 8*size(i, 0)
        return (f'u64 a={read(i,0)}, b={read(i,1)}, carry=!!(c->flags&{bit}); '
                f'u64 v=(u{w})(a+b+carry); '
                f'xflags(c,{bit},(v<a || (carry && v==a))?{bit}:0); '+write(i,0,'v'))
    if m == 'emms':
        return 'c->fp.fempty=255;'
    if m in ('movd', 'movq') and (Reg.is_mm(i.op0_register) or Reg.is_mm(i.op1_register)):
        v = (f'c->fp.st[{Reg.number(i.op1_register)}].sig'
             if Reg.is_mm(i.op1_register) else read(i, 1))
        put = (f'XB_MMW(&c->fp,{Reg.number(i.op0_register)},v);'
               if Reg.is_mm(i.op0_register) else write(i, 0, 'v'))
        return f'u64 v={v}; {put} XB_MMX(&c->fp);'
    if m == 'pextrw' and Reg.is_mm(i.op1_register):
        src = f'c->fp.st[{Reg.number(i.op1_register)}].sig'
        return write(i, 0, f'(u16)({src}>>{16*(i.immediate8 & 3)})')+' XB_MMX(&c->fp);'
    if Reg.is_mm(i.op0_register):
        return mmx(i, m)
    if m in MODERN:
        return modern(i, m)
    if m.startswith('v') or m in EXTENDED:
        return vector(i, m)
    if m.startswith('f'):
        return x87(i, m)
    if m.startswith("cvt") or any(Reg.is_xmm(i.op_register(j)) for j in range(i.op_count)):
        return simd(i, m)
    if m == 'cmpxchg16b':
        return (f'u64 a={address(i)}; if(a&15) {{ xtrap(c,{lit(i.ip)},13); return; }} '
                's64 pair[2]={(s64)c->rax,(s64)c->rdx}; '
                'if(_InterlockedCompareExchange128((volatile s64 *)c->map(c,a,16,1),'
                '(s64)c->rcx,(s64)c->rbx,pair)) c->flags|=ZF; '
                'else { c->flags&=~ZF; c->rax=(u64)pair[0]; c->rdx=(u64)pair[1]; }')
    if m in ALU:
        return alu(i, m)
    if m == 'movbe':
        w = size(i, 1)*8
        suffix = {16:'ushort', 32:'ulong', 64:'uint64'}[w]
        return write(i, 0, f'_byteswap_{suffix}((u{w}){read(i,1)})')
    if m == 'mov' and i.op1_register in SELECTORS:
        return write(i, 0, lit(SELECTORS[i.op1_register]))
    if m in ('mov', 'movnti', 'movzx', 'movsx', 'movsxd'):
        v = read(i, 1)
        if m.startswith('movs'):
            # MSVC 14.38 can lose a cast from a narrow signed type and keep the zero extension.
            top = lit(1<<size(i,1)*8-1)
            v = f'(u64)(s64)(s32){v}' if size(i,1) == 4 else f'(({v}^{top})-{top})'
        return write(i, 0, v)
    if m == 'lea':
        return write(i, 0, address(i, True))
    if m == 'push':
        return f'xpush(c,{read(i,0)},{-i.stack_pointer_increment});'
    if m == 'pop':
        n = i.stack_pointer_increment
        return f'u64 v=xpop(c,{n}); '+write(i, 0, 'v')
    if m in ('cdqe', 'cwde', 'cbw'):
        w = {'cdqe': 64, 'cwde': 32, 'cbw': 16}[m]
        return f'xput(&c->rax,{w},0,(u64)xb_lsx(c->rax,{w//2}));'
    if m in ('cqo', 'cdq', 'cwd'):
        w = {'cqo': 64, 'cdq': 32, 'cwd': 16}[m]
        return f'xput(&c->rdx,{w},0,0ull-((c->rax>>{w-1})&1));'
    if m in ('call', 'jmp'):
        target = read(i, 0)
        if m == 'call':
            return f'xcall(c,{target},{lit(i.next_ip)}); if(c->trap) return;'
        return f'c->rip={target}; c->dispatch(c); return;'
    if m == 'ret':
        if i.stack_pointer_increment != 8+(i.immediate16 if i.op_count else 0):
            raise Refusal('ret16')
        return f'c->rip=xpop(c,8); c->rsp+={i.stack_pointer_increment-8}; return;'
    if m.startswith(('cmov', 'set')) and i.condition_code:
        test = f'xcond(c,{i.condition_code-1})'
        if m.startswith('set'):
            return write(i, 0, f'(u64){test}')
        return f'u64 v={read(i,1)}; '+write(i, 0, f'{test}?v:{read(i,0)}')
    w = 8*size(i, 0) if i.op_count else 0
    if m in ('mul', 'imul'):
        sign = int(m == 'imul')
        if i.op_count == 1:
            return f'xmul(c,{w},c->rax,{read(i,0)},{sign},1);'
        a, b = (read(i, j) for j in range(i.op_count-2, i.op_count))
        return write(i, 0, f'xmul(c,{w},{a},{b},1,0)')
    if m in ('div', 'idiv'):
        return (f'if(!xdiv(c,{w},{read(i,0)},{int(m == "idiv")})) '
                f'{{ c->rip={lit(i.ip)}; c->trap=1; return; }}')
    if m in ('bsr', 'bsf'):
        return (f'u64 v=xscan(c,{read(i,1)},{int(m=="bsr")}); '
                'if(!(c->flags & ZF)) '+write(i, 0, 'v'))
    if m == 'popcnt':
        return (f'u64 v={read(i,1)}; u32 n=0; xflags(c,STATUS,v?0:ZF); '
                'while(v) { ++n; v&=v-1; } '+write(i, 0, 'n'))
    if m == 'bswap' and w == 16:
        # Undefined architecturally. Match the observed Intel write to AX.
        return write(i,0,'0')
    if m == 'bswap' and w in (32, 64):
        fn = '_byteswap_uint64' if w == 64 else '_byteswap_ulong'
        return write(i, 0, f'{fn}((u{w}){read(i,0)})')
    raise Refusal(m)


def render(i, dead):
    if i.ip not in dead:
        return '{ '+operation(i)+' }'
    mask = dead[i.ip]
    # A memory destination keeps its store, and a compare keeps a read that can fault.
    if mask or i.op0_kind == K.MEMORY or (name(i) in ('cmp','test') and i.op1_kind == K.MEMORY):
        return '{ '+alu(i,name(i),mask)+' }'
    return result_only(i)


def checked(seq):
    code = {i.ip:i for i in seq}
    dead = dead_flags(code,list(code),set(),checked=True)
    return [render(i,dead) for i in seq]


def region(seq, dead):
    """Unmasked FP can fault, so keep its original instruction boundaries.
    Masked arithmetic has no observers and can share register and flag state.
    """
    ordinary = [line for i in seq if (line:=render(i,dead))]
    if len(ordinary)<2:
        return ordinary
    if not any('xmx_enter' in line for line in ordinary):
        return cached(ordinary)
    fast = cached(checked(seq))
    return ['if((c->fp.mxcsr&0x1f80u)==0x1f80u) {',*fast,'} else {',*ordinary,'}']


def verified_leaf(f):
    """Closed leaf with an ordinary RET and no way to change the return slot.
    Reuse the independently emitted callee verbatim, including the actual POP.
    The target must additionally exclude unwind regions and verify dispatch.
    """
    if f.error or f.switches or f.entries or f.data_stops or not 1 <= len(f.code) <= 20:
        return
    pc = f.start
    for j,i in enumerate(f.code.values()):
        if i.ip != pc:
            return
        pc = i.next_ip
        if j == len(f.code)-1:
            if name(i)!='ret' or i.len!=1 or i.stack_pointer_increment!=8:
                return
        elif not (plain(i) or vector_op(i)) or Reg.full_register(i.op0_register)==R.RSP:
            return
    lines = translate(f,threaded=True).splitlines()
    # No entry switch, internal label, branch, tick or alternate exit.
    if (lines[1]!=f'goto L{f.start:x};' or not lines[2].startswith(f'L{f.start:x}: ')
            or lines[-2]!='{ c->rip=xpop(c,8); c->rsp+=0; return; }'):
        return
    return lines[3:-1]


def translate(f, *, threaded=False, cache=True, arena=False, leaves=None, static=None, chain=False,
              effects=None, traffic=None, safepoints=()):
    """static(va,n,write) selects register frames and resolves fixed image bytes.
    chain lets a framed part continue at the next one, see frame.py.
    Branches in f.spins leave the part even when it holds their target, see spin.py.
    """
    if f.error or f.start not in f.code:
        raise Refusal(f.error or 'empty')
    entries = sorted(set(getattr(f, 'entries', ())).intersection(f.code)-{f.start})
    blocks = {f.start, *entries}
    for a, i in f.code.items():
        if i.flow_control in (Flow.UNCONDITIONAL_BRANCH, Flow.CONDITIONAL_BRANCH):
            blocks.add(i.near_branch_target)
        blocks.update(f.switches.get(a, ()))

    spins = getattr(f, 'spins', ())
    back = {f.code[a].near_branch_target for a in spins}.intersection(f.code)
    if back and (not threaded or back.difference(entries,[f.start])):
        raise ValueError('a wait needs threaded calls and an entry')

    def edge(t, wait=False):
        if t in f.code and not wait:
            return f'goto L{t:x};'
        dispatch = '' if threaded else 'c->dispatch(c); '
        return f'c->rip={lit(t)}; {dispatch}return;'

    # Cases guard even computed targets. No host code pointers in guest state.
    lines = [f'void x64_{f.start:x}(X64Cpu *c) {{', f'goto L{f.start:x};']
    if entries:
        lines[1:1] = ['switch(c->rip) {', *(f'case {lit(t)}: goto L{t:x};' for t in entries),
                      'default: break; }']
    ordered = sorted(f.code)
    dead = dead_flags(f.code, ordered, blocks, checked=static is not None and not safepoints, spins=spins)
    starts, ends = windows(f.code,ordered,blocks,checked) if arena and not spins else ({},set())
    pending = []
    framed = static is not None
    if framed and not threaded:
        raise ValueError('frames need threaded calls')
    conditions, captures = fuse(f.code,ordered,blocks) if framed else ({},{})
    cache = cache and not framed

    def finished(line, pc):
        if pc in captures:
            line = capture(line,captures[pc])
        return line.replace(*conditions[pc]) if pc in conditions else line

    for j, pc in enumerate(ordered):
        i = f.code[pc]
        local = cache and pc not in getattr(f, 'data_stops', ()) and (plain(i) or vector_op(i,checked=True))
        contiguous = j+1 < len(ordered) and ordered[j+1] == i.next_ip
        if pending and (not local or pc in blocks or pc in starts):
            lines.extend(region(pending,dead))
            pending.clear()
        if pc in blocks:
            lines.append(f'L{pc:x}: ;' if framed else
                         f'L{pc:x}: c->rip={lit(pc)}; if(c->tick) c->tick(c);')
        if pc in starts:
            lines.extend(starts[pc])
        if local or pc in dead:
            if local:
                pending.append(i)
            elif body:=render(i,dead):
                lines.append(finished(body,pc))
            if pending and (not contiguous or pc in ends):
                lines.extend(region(pending,dead))
                pending.clear()
            if pc in ends:
                lines.append(f'F{pc:x}: ;')
            if not contiguous:
                if i.next_ip in f.code:
                    raise Refusal('overlapping-instructions')
                lines.append(edge(i.next_ip))
            continue
        if pc in getattr(f, 'data_stops', ()):
            # Returning through padding would otherwise dispatch into RVA data.
            lines.append(f'c->rip={lit(i.next_ip)}; abort();')
            continue
        if pc in f.switches:
            lines.append(f'switch({read(i,0)}) {{')
            for t in f.switches[pc]:
                lines.append(f'case {lit(t)}: '+edge(t))
            lines.append('default: abort(); }')
            continue
        if i.flow_control == Flow.CONDITIONAL_BRANCH:
            if name(i) == 'loop':
                # Address size selects the counter. ECX writes clear its high half.
                width = 32 if i.code == Code.LOOP_REL8_64_ECX else 64
                lines.append(f'c->rcx=(u{width})(c->rcx-1);')
                test = 'c->rcx'
            elif name(i) in ('jrcxz', 'jecxz'):
                test = '!c->rcx' if name(i)=='jrcxz' else '!(u32)c->rcx'
            elif i.condition_code and name(i).startswith('j'):
                test = f'xcond(c,{i.condition_code-1})'
            else:
                raise Refusal(name(i))
            lines.append(finished(f'if({test}) {{ ',pc)+edge(i.near_branch_target,pc in spins)+' }')
        elif i.flow_control == Flow.UNCONDITIONAL_BRANCH:
            lines.append(edge(i.near_branch_target,pc in spins))
            continue
        else:
            if threaded and i.flow_control in (Flow.CALL, Flow.INDIRECT_CALL):
                # Read target before changing RSP (including CALL [RSP+n]).
                leaf = leaves.get(i.near_branch_target) if leaves and i.flow_control==Flow.CALL else None
                call = f'{{ u64 dest={read(i,0)}; xpush(c,{lit(i.next_ip)},8); c->rip=dest;'
                resume = chain and i.next_ip in entries and effects is not None
                if leaf:
                    lines.extend([call,'if(x64_take_leaf(c)) {',*leaf[:-1]])
                    if resume:
                        lines.append(leaf[-1].replace('return;',f'/*resume:{i.next_ip:x}*/ return;'))
                    else:
                        lines.append(leaf[-1])
                    lines.append('} return; }')
                elif resume and i.flow_control==Flow.CALL and i.near_branch_target in effects:
                    lines.extend([call,f'/*direct:{i.near_branch_target:x}:{i.next_ip:x}*/','return; }'])
                elif chain and effects is not None and i.flow_control==Flow.INDIRECT_CALL:
                    lines.append(call+f' to=w64_ic(cpu,{lit(i.ip)},dest); return; }}')
                else:
                    lines.append(call+' return; }')
                continue
            if threaded and i.flow_control == Flow.INDIRECT_BRANCH:
                lines.append(f'c->rip={read(i,0)}; return;')
                continue
            lines.append(finished('{ '+operation(i)+' }',pc))
            if i.flow_control in (Flow.RETURN, Flow.INDIRECT_BRANCH, Flow.INTERRUPT, Flow.EXCEPTION):
                continue
        if pc in ends:
            lines.append(f'F{pc:x}: ;')
        if not contiguous:
            if i.next_ip in f.code:
                raise Refusal('overlapping-instructions')
            lines.append(edge(i.next_ip))
    lines.append('}')
    body = '\n'.join(frame(lines,static,chain,effects,traffic,safepoints) if framed else lines)
    # Scope optional ISA requirements to the emitted body, including any
    # copied instructions. Other translated functions keep the baseline ISA.
    features = [feature for intrinsic, feature in (('_mm_aes','aes'), ('_mm_clmul','pclmul'))
                if intrinsic in body]
    if features:
        return f'X64_TARGET("{",".join(features)}") '+body
    return body
