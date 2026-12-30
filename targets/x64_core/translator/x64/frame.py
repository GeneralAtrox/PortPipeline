"""Hold guest registers in a local frame for a whole translated part.

The canonical emitter reads and writes X64Cpu for every operand, and any store
to guest RAM can alias it. Here the same operations act on a local copy that
never escapes, so the host compiler allocates host registers across labels.
Operations that need the full machine run on the real CPU between a store and
a reload. The target promises no tick and no custom mapper (x64_view checks).
"""
import re

from .decode import Flow, K, name, size
from .flags import OPS
from .interproc import partial

GPRS = 'rax rcx rdx rbx rsp rbp rsi rdi r8 r9 r10 r11 r12 r13 r14 r15'.split()
GPR = re.compile(r'(?<!\w)c->(?:r\[(\d+)\]|(%s)\b)' % '|'.join(GPRS))
ASSIGNED = re.compile(r'(?:(?:&|\+\+|--)c->(?:r\[(\d+)\]|(%s)\b)|(?<!\w)c->(?:r\[(\d+)\]|(%s)\b)'
                      r'\s*(?:=(?!=)|[-+|&^]=|<<=|>>=))' % (('|'.join(GPRS),)*2))
FLAGS = {'xalu','xalu_live','xflags','xcond','xmul','xscan','xrotate_carry','xdouble_shift',
         'xcount','xbmi','xlocked','xdiv'}
LOCAL = FLAGS | {'xread','xwrite','xpush','xpop','map','x64_take_leaf','tick'}
PASSED = re.compile(r'(\w+)\((?:X64Cpu \*)?c(?=[,)])')
MACHINE = re.compile(r'(?<!\w)c->(fp|rip|tsc|rng|trap|k|fip|fdp|fop|context|gs_base|fs_base)\b')
VECTOR = re.compile(r'(?<!\w)c->ymm\[(\d+)\](\.\w+(?:\[\d+\])?)?')
# Remove only by-value XMM and wide operands. Aliased lanes, addresses, assignments
# and unknown forms conservatively keep their write-back.
XMM_INPUT = re.compile(r'(?<=[=(,])c->ymm\[\d+\]\.(?:xmm|wide)(?=[,;)])')
GUARD = re.compile(r'u32 saved=xmx_enter\(c\); (.*?) xmx_leave\(c,saved\);')
UPPER = 'for(u32 k=0;k<16;++k) memset(c->ymm[k].b+16,0,48);'
LITERAL = r'\(\(0x([0-9a-f]+)ull\)\)'
EDGE = re.compile(r'c->rip=0x([0-9a-f]+)ull; return;')
CALLED = re.compile(r'u64 dest=0x([0-9a-f]+)ull;')
STACK = r'\(\(0x[0-9a-f]+ull\+c->r\[4\]\*1\)\)'

# Operations with no floating-point status, so either MXCSR suits them.
NEUTRAL = {'xput','xalu','xalu_live','xhost_read','xhost_write','xv_read','xv_write',
           'X64_STACK_PTR','X64_VIEW_PTR','_mm_loadu_si128','_mm_storeu_si128',
           '_mm_cvtsi64_si128','_mm_extract_epi64','_mm_xor_si128'}

SUB = {2:'fa<fb', 3:'fa>=fb', 4:'fa==fb', 5:'fa!=fb', 6:'fa<=fb', 7:'fa>fb', 8:'(s{0})(fa-fb)<0',
       9:'(s{0})(fa-fb)>=0', 12:'(s{0})fa<(s{0})fb', 13:'(s{0})fa>=(s{0})fb',
       14:'(s{0})fa<=(s{0})fb', 15:'(s{0})fa>(s{0})fb'}
RESULT = {4:'fa==0', 5:'fa!=0', 8:'(s{0})fa<0', 9:'(s{0})fa>=0'}
LOGIC = {**RESULT, 6:'fa==0', 7:'fa!=0', 12:'(s{0})fa<0', 13:'(s{0})fa>=0',
         14:'(s{0})fa<=0', 15:'(s{0})fa>0'}


def producer(i):
    """The condition table and the captured operands for one flag writer."""
    m = name(i)
    if m not in OPS or m in ('adc', 'sbb') or i.has_lock_prefix:
        return
    w = 8*size(i, 0)
    if m in ('cmp', 'sub'):
        return SUB, w, f'fa=(u{w})old; fb=(u{w})b;'
    expr = {'inc':'old+1', 'dec':'old-1', 'neg':'0ull-old'}.get(m) or f'old{OPS[m]}b'
    return LOGIC if m in ('and','test','or','xor') else RESULT, w, f'fa=(u{w})({expr});'


def fuse(code, ordered, blocks):
    """Pair a condition with the operands of the instruction that set its flags.
    Only adjacent code without a label qualifies. The full flags remain exact.
    """
    conditions, captures = {}, {}
    last = None
    prior = None
    for pc in ordered:
        i = code[pc]
        if pc in blocks or prior is None or prior.next_ip != pc:
            last = None
        if last and i.condition_code and name(i).startswith(('j', 'set', 'cmov')):
            table, w, capture = producer(last)
            expr = table.get(i.condition_code-1)
            if expr:
                conditions[pc] = (f'xcond(c,{i.condition_code-1})', '(int)('+expr.format(w)+')')
                captures[last.ip] = capture
        if i.flow_control in (Flow.CALL, Flow.INDIRECT_CALL):
            last = None
        elif i.rflags_modified:
            last = i if producer(i) else None
        prior = i
    return conditions, captures


def capture(line, text):
    at = line.index(';', line.index('u64 old='))+1
    return line[:at]+' '+text+line[at:]


def registers(found):
    return {int(a) if a else GPRS.index(b) for a,b in found}


def constant(line, static):
    """Direct access to image bytes whose section permissions are known now."""
    def access(form):
        def replace(match):
            va, n = int(match[1],16), int(match[2])
            write = form == 'write' or (form == 'map' and match[3] == '1')
            at = static(va, n, write)
            if at is None:
                return match[0]
            host = f'vw.image+0x{at:x}u'
            return (f'({host})' if form == 'map' else f'xhost_read({host},{n})' if form == 'read'
                    else f'xhost_write({host},{n},')
        return replace
    held = re.search(r'u64 a=('+LITERAL+r');', line)
    if held:
        line = re.sub(r'(?<=xread\(c,)a(?=,)|(?<=xwrite\(c,)a(?=,)', held[1], line)
    line = re.sub(r'xread\(c,'+LITERAL+r',(\d+)\)', access('read'), line)
    line = re.sub(r'xwrite\(c,'+LITERAL+r',(\d+),', access('write'), line)
    line = re.sub(r'c->map\(c,'+LITERAL+r',(\d+),([01])\)', access('map'), line)
    if held and not re.search(r'\ba\b', line.replace(held[0],'')):
        line = line.replace(held[0]+' ','')
    return line


def lane(match):
    return f'(u64)_mm_extract_epi64(c->ymm[{match[1]}].xmm,{match[2]})'


def operate(line):
    """Rewrite one canonical operation for the frame. Memory uses the view."""
    line = re.sub(r'c->map\(c,(%s),(\d+),1\)' % STACK, r'X64_STACK_PTR(&vw,\1,\2,1)', line)
    line = re.sub(r'xwrite\(c,(%s),(\d+),' % STACK, r'xhost_write(X64_STACK_PTR(&vw,\1,\2,1),\2,', line)
    line = line.replace('c->map(c,','X64_VIEW_PTR(&vw,')
    for op in ('read','write'):
        line = line.replace(f'x{op}(c,', f'xv_{op}(&vw,')
    for op in ('push','pop','locked'):
        line = line.replace(f'x{op}(c', f'xv_{op}(&vw,c')
    line = line.replace('x64_take_leaf(c)','x64_take_leaf(cpu)').replace('return;','goto Xout;')
    line = re.sub(r'(?<!\w)c->ymm\[(\d+)\]\.q\[([01])\](?!=)', lane, line)
    return MACHINE.sub(r'cpu->\1', line)


def chained(line):
    """Name the next part as T_<pc> where the target is known. A taken leaf has
    already returned, so it continues at the guest RIP.
    """
    line = EDGE.sub(r'c->rip=0x\1ull; to=T_\1; return;', line)
    known = CALLED.search(line)
    if known:
        line = line.replace('c->rip=dest;', f'c->rip=dest; to=T_{known[1]};')
    return line.replace('if(x64_take_leaf(c)) {','if(x64_take_leaf(c)) { to=NULL;')


def neutral(line):
    return (not re.search(r'\bgoto\b|\breturn\b|^L\w+:', line)
            and set(re.findall(r'(\w+)\(', line)) <= NEUTRAL)


def fault_stores(kinds, stores, safepoints):
    """Publish only slots touched since the preceding fault boundary.

    Dispatch entries start with the architectural state already in cpu.
    Any internal edge (including a switch, backedge or leaf continuation)
    can bypass a previous publication. Force the full set at such joins.
    """
    if not safepoints:
        return {}
    body = '\n'.join(line for _,line in kinds)
    internal = body[body.index('\nL'):] if '\nL' in body else body
    joins = set(re.findall(r'goto L([0-9a-f]+);|/\*(?:direct:\w+|resume):(\w+)\*/', internal))
    targets = {int(a or b,16) for a,b in joins}
    result, touched = {}, set()
    for full,line in kinds:
        if line.startswith('L') and line.endswith(': ;'):
            pc = int(line[1:-3],16)
            if pc in targets:
                touched.update(index for index,_ in stores)
            if pc in safepoints:
                result[pc] = ' '.join(s for index,s in stores if index in touched)
                touched.clear()
        elif full:
            # A full-machine helper stores and reloads the entire frame.
            touched.clear()
        else:
            touched.update(registers((a or c,b or d) for a,b,c,d in ASSIGNED.findall(line)))
            touched.update(16+int(r) for r,_ in VECTOR.findall(XMM_INPUT.sub('',line)))
            called = set(PASSED.findall(line))
            if called & {'xpush','xpop'}:
                touched.add(4)
            if called & {'xdiv','xmul','xlocked'}:
                touched.update((0,2))
            if called & FLAGS or 'c->flags' in line:
                touched.add(None)
    return result


def frame(lines, static=lambda va,n,write: None, chain=False, effects=None, traffic=None, safepoints=()):
    """lines is a threaded canonical body. Returns the same function framed.
    chain ends every ordinary exit in X64_NEXT, which may tail call the next part.
    """
    head, *body, end = lines
    kinds = []
    fp = False
    for line in body:
        line, guards = GUARD.subn(r'\1', line)
        if guards:
            line = line.replace('XFP(c->fp.mxcsr,', 'XFP(cpu->fp.mxcsr,')
            fp = True
        line = line.replace(' if(c->tick) c->tick(c);','').replace('if(c->tick) c->tick(c); ','')
        full = set(PASSED.findall(line))-LOCAL or 'memset(c->ymm,' in line or 'c->zmm[' in line
        kinds.append((bool(full), line))
    plain = [line for full,line in kinds if not full]
    text = '\n'.join(plain)
    used = registers(GPR.findall(text))
    dirty = registers((a or c,b or d) for a,b,c,d in ASSIGNED.findall(text))
    called = set(PASSED.findall(text))
    if called & {'xpush','xpop'}:
        used.add(4); dirty.add(4)
    if 'xdiv' in called or re.search(r'\{ xmul\(', text):
        used.update((0,2)); dirty.update((0,2))
    if 'X_CMPXCHG' in text:
        used.add(0)
    used |= dirty
    flags = bool(called & FLAGS) or 'c->flags' in text
    vectors = {}
    for r,member in VECTOR.findall(text.replace(UPPER,'')):
        wide = member not in ('.xmm','.q[0]','.q[1]')
        vectors[int(r)] = vectors.get(int(r),False) or wide or 'c->ymm['+r+']'+member+'=' in text and 'q' in member
    load = [(r,f'c->r[{r}]=cpu->r[{r}];') for r in sorted(used)]
    store = [(r,f'cpu->r[{r}]=c->r[{r}];') for r in sorted(dirty)]
    spill = {int(r) for r,_ in VECTOR.findall(XMM_INPUT.sub('',text))} if vectors else set()
    for r,wide in sorted(vectors.items()):
        slot = f'ymm[{r}]'+('' if wide else '.xmm')
        load.append((16+r,f'c->{slot}=cpu->{slot};'))
        if r in spill:
            store.append((16+r,f'cpu->{slot}=c->{slot};'))
    if flags:
        load.append((None,'c->flags=cpu->flags;'))
        store.append((None,'cpu->flags=c->flags;'))
    publish = fault_stores(kinds,store,safepoints)
    loads, stores = load, store
    load, store = (' '.join(s for _,s in group) for group in (loads,stores))
    enter, leave = (' mx=xmx_enter(cpu);', ' xmx_leave(cpu,mx);') if fp else ('','')
    out = []
    host = False # Consecutive x87 operations share one switch to the host MXCSR.
    for full,line in kinds:
        direct = re.fullmatch(r'/\*direct:(\w+):(\w+)\*/',line)
        resume = re.search(r'/\*resume:(\w+)\*/',line)
        if traffic is not None and CALLED.search(line):
            traffic['direct'] += 1
        if direct or resume:
            target = (direct or resume).groups()[-1]
            again = f'if(cpu->rip==0x{target}ull && w64_continue(cpu)) goto L{target};'
            if direct:
                save,reload = partial(effects[int(direct[1],16)],loads,stores)
                line = (f'if(w64_enter(cpu,to)) {{ {" ".join(save)}{leave} to(cpu); '
                        f'w64_leave(cpu); to=NULL; {" ".join(reload)}{enter} {again} }}')
            else:
                save,reload = [],[]
                line = operate(line).replace(resume[0],again)
            if traffic is not None:
                traffic['partial' if direct else 'inline'] += 1
                # Count only paired, same-part continuations. Unproved
                # edges contribute no savings. Do not count EFLAGS.
                for kind,slots,kept in (('save',stores,save),('load',loads,reload)):
                    for index,assignment in slots:
                        if index is not None:
                            group = 'gpr' if index<16 else 'xmm'
                            traffic[f'{group}_{kind}'] += 1
                            if assignment not in kept:
                                traffic[f'{group}_{kind}_removed'] += 1
        elif full:
            line = re.sub(r'\bc\b','cpu',line)
            line = store+('' if host else leave)+' '+line+' '+load+enter
            host = False
        elif UPPER in line:
            clear = ' '.join(f'memset(c->ymm[{r}].b+16,0,48);' for r,w in sorted(vectors.items()) if w)
            line = line.replace(UPPER,'for(u32 k=0;k<16;++k) memset(cpu->ymm[k].b+16,0,48); '+clear)
        else:
            outside = fp and 'c->fp' in line
            line = operate(constant(chained(line) if chain else line,static))
            if outside:
                line = line if host else leave+' '+line
                host = True
            elif host and not neutral(line):
                line = enter+' '+line
                host = False
        if safepoints and line.startswith('L') and line.endswith(': ;'):
            pc = int(line[1:-3],16)
            if pc in safepoints:
                line += f' {publish[pc]} cpu->rip=0x{pc:x}ull;'
        out.append(line)
    text = '\n'.join(out)
    setup = [head.replace('(X64Cpu *c)','(X64Cpu *cpu)')]
    if 'vw' in text:
        setup.append('const X64View vw=x64_view(cpu);')
    if load or re.search(r'\bc\b', text):
        setup.append('X64Cpu frame; X64Cpu *const c=&frame; (void)c;')
    if re.search(r'\bfa\b', text):
        setup.append('u64 fa=0,fb=0; (void)fb;')
    if chain and 'goto Xout;' in text:
        setup.append('X64Fn *to=NULL;')
    if fp:
        setup.append('u32 mx=xmx_enter(cpu);')
    if load:
        setup.append(load)
    if host:
        out.append(enter)
    finish = ['Xout: ;'] if 'goto Xout;' in text else []
    if finish:
        finish.append((store+leave).strip() or '(void)cpu;')
        if chain:
            finish.append('X64_NEXT(cpu,to);')
    return [*setup, *out, *finish, end]
