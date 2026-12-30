"""Scalar extensions, traps and feature discovery."""
from iced_x86 import Code
from .decode import K, R, size
from .operands import read, write, lit

BMI = set('andn blsi blsmsk blsr bextr bzhi'.split())
MODERN = BMI | set(('rcr rcl wait shlx shrx sarx rorx mulx pext pdep shld shrd lzcnt tzcnt crc32 '
                    'cpuid xgetbv int int3 ud2 mfence lfence sfence ldmxcsr stmxcsr '
                    'vldmxcsr vstmxcsr '
                    'cld std clc stc cmc sahf lahf').split())


def modern(i, m):
    if m == 'wait':
        return f'if(c->fp.fsw&128) {{ xtrap(c,{lit(i.ip)},16); return; }}'
    if m == 'cpuid':
        return 'xcpuid(c);'
    if m == 'xgetbv':
        return f'if((u32)c->rcx) {{ xtrap(c,{lit(i.ip)},13); return; }} c->rax=7; c->rdx=0;'
    if m in ('int', 'int3', 'ud2'):
        n = i.immediate8 if m == 'int' else 3 if m == 'int3' else 6
        return f'xtrap(c,{lit(i.next_ip if m != "ud2" else i.ip)},{n}); return;'
    if m.endswith('fence'):
        return f'(void)c; _mm_{m}();'
    if m.endswith('ldmxcsr'):
        return (f'u32 v=(u32){read(i,0)}; if(v>>16) {{ xtrap(c,{lit(i.ip)},13); return; }} '
                'c->fp.mxcsr=v;')
    if m.endswith('stmxcsr'):
        return write(i, 0, 'c->fp.mxcsr')
    if m in ('cld', 'std', 'clc', 'stc', 'cmc'):
        op = {'cl': '&=~', 'st': '|=', 'cm': '^='}[m[:2]]
        return f'c->flags{op}{1024 if m.endswith("d") else 1}u;'
    if m == 'sahf':
        return 'xflags(c,0xd5,(u32)(c->rax>>8));'
    if m == 'lahf':
        return 'xput(&c->rax,8,8,(c->flags & 0xd5)|2);'
    w = size(i, 0)*8
    a = read(i, 1)
    b = read(i, 2) if i.op_count > 2 else '0'
    if m in ('rcr', 'rcl'):
        return write(i,0,f'xrotate_carry(c,{w},{read(i,0)},{a},{int(m=="rcl")})')
    if m in BMI:
        v = f'xbmi(c,{w},B_{m.upper()},{a},{b})'
    elif m in ('shld', 'shrd'):
        v = f'xdouble_shift(c,{w},{read(i,0)},{a},{b},{int(m=="shld")})'
    elif m in ('tzcnt', 'lzcnt'):
        v = f'xcount(c,{w},{a},{int(m=="lzcnt")})'
    elif m in ('pext', 'pdep'):
        v = f'xpermute_bits({a},{b},{int(m=="pdep")})'
    elif m == 'mulx':
        body = f'u64 hi,lo=_umul128(c->rdx,{b},&hi);' if w == 64 else f'u64 lo=(u32)c->rdx*{b},hi=lo>>32;'
        return body+write(i, 1, 'lo')+write(i, 0, 'hi')
    elif m == 'rorx':
        v = f'_rotr{64 if w==64 else ""}((u{w}){a},{i.immediate8})'
    elif m == 'crc32':
        n = 8*size(i, 1)
        v = f'_mm_crc32_u{n}((u32){read(i,0)},(u{n}){a})'
    else:
        op = '<<' if m == 'shlx' else '>>'
        cast = f'(s{w})' if m == 'sarx' else ''
        v = f'(u64)({cast}{a}{op}({b}&{w-1}))'
    return write(i, 0, v)


def string_op(i,m):
    """Truncate before segment addition and after every index/count update."""
    n = 1 << 'bwdq'.index(m[-1])
    op = m[:-1]
    narrow = any(k in (K.MEMORY_SEG_ESI,K.MEMORY_ESEDI) for k in (i.op0_kind,i.op1_kind))
    cast = '(u32)' if narrow else ''
    seg = {R.FS:'c->fs_base+',R.GS:'c->gs_base+'}.get(i.segment_prefix,'')
    src = op in ('movs','cmps','lods')
    dst = op != 'lods'
    value = f'xread(c,{seg}{cast}c->rsi,{n})' if src else 'c->rax'
    target = f'{cast}c->rdi'
    compare = op in ('cmps','scas')
    if compare:
        body = f'u64 v={value}; xalu(c,X_SUB,{8*n},v,xread(c,{target},{n}));'
    elif dst:
        body = f'xwrite(c,{target},{n},{value});'
    elif i.has_rep_prefix or i.has_repne_prefix:
        # Use the real CPU for this faultable loop. MSVC 14.38 /O2 crashes
        # optimizing the framed addr32 loop, even with a volatile load.
        return f'xrep_lods(c,{n},{int(narrow)},{seg[:-1] or "0"});'
    else:
        body = f'xput(&c->rax,{8*n},0,{value});'
    body += f' u64 step=(c->flags&1024)?0ull-{n}:{n};'
    for r,used in [('rsi',src),('rdi',dst)]:
        if used:
            body += f' c->{r}={cast}(c->{r}+step);'
    if not (i.has_rep_prefix or i.has_repne_prefix):
        return body
    body += f' c->rcx={cast}(c->rcx-1);'
    if compare:
        stop = '!' if i.has_rep_prefix else ''
        body += f' if({stop}(c->flags&ZF)) break;'
    # Even with ECX zero this Intel CPU zero-extends ECX and the fast
    # MOVS/STOS indices. CMPS, SCAS and LODS keep untouched indices.
    setup = ''
    if narrow:
        setup = 'c->rcx=(u32)c->rcx; '
        if op in ('movs','stos'):
            setup += 'c->rdi=(u32)c->rdi; '
        if op=='movs':
            setup += 'c->rsi=(u32)c->rsi; '
    return setup+f'while(c->rcx) {{ if(c->tick) c->tick(c); {body} }}'


def stack_op(i,m):
    if m.startswith('pushf'):
        return f'xpush(c,(c->flags&0x3c7fd5u)|2u,{-i.stack_pointer_increment});'
    if m.startswith('popf'):
        # CPL 3 preserves IOPL, VIF and VIP. IF changes only at IOPL 3.
        n = i.stack_pointer_increment
        mask = '0x4dd5u' if n==2 else '0x244dd5u'
        return (f'u32 v=(u32)xpop(c,{n}), mask={mask}; '
                'if((c->flags&0x3000u)==0x3000u) mask|=0x200u; '
                'xflags(c,mask,v); c->flags=(c->flags&0x3c7fd5u)|2u;')
    n = 2 if i.code in (Code.ENTERW_IMM16_IMM8,Code.LEAVEW) else 8
    if m=='leave':
        return f'c->rsp=c->rbp; xput(&c->rbp,{8*n},0,xpop(c,{n}));'
    level = i.immediate8_2nd & 31
    body = f'xpush(c,c->rbp,{n}); u64 new_bp=c->rsp; '
    if level>1:
        body += (f'for(u32 j=1;j<{level};j++) '
                 f'xpush(c,xread(c,c->rbp-j*{n},{n}),{n}); ')
    if level:
        body += f'xpush(c,new_bp,{n}); '
    return body+f'xput(&c->rbp,{8*n},0,new_bp); c->rsp-={i.immediate16};'
