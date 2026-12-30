"""Explicit VEX operand order. All vector sources are read before a destination write."""
from iced_x86 import EncodingKind
from .decode import Reg, K, size, name
from .operands import read, write, address, Refusal
from .packed import BINARY, UNARY, reg, sparse
from .simd import guarded, floating, ordered_nan

EXTENDED = set(BINARY) | set(UNARY) | set((
    'aesenc aesenclast aesdec aesdeclast aesimc aeskeygenassist pclmulqdq '
    'movddup movshdup movsldup lddqu movntps movntpd movntdq movntdqa '
    'pextrb pextrw pextrd pextrq extractps insertps ptest '
    'pcmpestrm64 pcmpestri64 maskmovdqu pcmpistri pcmpestri pcmpistrm pcmpestrm rsqrtss rsqrtps rcpss rcpps '
    'dpps dppd shufpd blendps blendpd blendvps blendvpd '
    'haddps haddpd hsubps hsubpd addsubps addsubpd roundss roundsd roundps roundpd').split())


def mm(n):
    return '_mm256' if n == 32 else '_mm'


def value(i, j):
    n = size(i, j)
    if i.op_kind(j) == K.MEMORY and n in (16, 32):
        return f'{mm(n)}_loadu_si{n*8}((const __m{n*8}i*)c->map(c,{address(i)},{n},0))'
    if Reg.is_xmm(i.op_register(j)) or Reg.is_ymm(i.op_register(j)):
        return reg(i.op_register(j))+('.wide' if n == 32 else '.xmm')
    return f'_mm_cvtsi64_si128((s64){read(i,j)})'


def cast(v, n, ty):
    return f'{mm(n)}_castsi{max(16,n)*8}_{ty}({v})'


def pcmp(i, op):
    wide = op.endswith('64')
    op = op.removesuffix('64')
    explicit = op.startswith('pcmpe')
    a, b = value(i, 0), value(i, 1)
    args = 'a,(int)c->rax,b,(int)c->rdx' if explicit else 'a,b'
    if wide:
        args = 'a,xlength(c->rax),b,xlength(c->rdx)'
    prefix = '_mm_'+op[1:-1]
    expr = lambda s: f'{prefix}{s}({args},{i.immediate8})'
    dst = f'c->rcx=(u32){expr("i")};' if op.endswith('i') else f'c->ymm[0].xmm={expr("m")};'
    if op.endswith('m') and name(i).startswith('v'):
        dst += ' memset(c->ymm[0].b+16,0,48);'
    flags = '|'.join(f'((u32){expr(s)}*{flag})' for s, flag in zip('czso', ('CF', 'ZF', 'SF', 'OF')))
    return f'__m128i a={a},b={b}; xflags(c,STATUS,{flags}); '+dst


def vector(i, m):
    vex = m.startswith('v')
    op = m[1:] if vex else m
    if i.encoding == EncodingKind.EVEX and (op not in ('pmullq', 'psraq') or
            i.has_op_mask or i.is_broadcast or any(Reg.is_zmm(i.op_register(j)) for j in range(i.op_count))):
        raise Refusal('evex:'+m)
    if op == 'maskmovdqu':
        if i.op0_kind != K.MEMORY_SEG_RDI or i.segment_prefix:
            raise Refusal('maskmov address')
        return (f'u8 *src=(u8*)&{reg(i.op1_register)}, *mask=(u8*)&{reg(i.op2_register)}; '
                'for(u32 l=0;l<16;++l) if(mask[l]&128) xwrite(c,c->rdi+l,1,src[l]);')
    if op in ('zeroupper', 'zeroall'):
        return ('memset(c->ymm,0,16*sizeof(X64Vector));' if op == 'zeroall' else
                'for(u32 k=0;k<16;++k) memset(c->ymm[k].b+16,0,48);')
    if 'gather' in op or op in ('maskmovps','maskmovpd','pmaskmovd','pmaskmovq'):
        return sparse(i, op)
    if op.removesuffix('64') in ('pcmpistri', 'pcmpestri', 'pcmpistrm', 'pcmpestrm'):
        return pcmp(i, op)
    n = size(i, 0)
    width = max(16, n)
    p = mm(width)
    imm = i.immediate8 if i.op_count and i.op_kind(i.op_count-1) == K.IMMEDIATE8 else None
    last = i.op_count-1-int(imm is not None)
    if last < 1:
        raise Refusal(m)
    j = 1 if vex and last >= 2 else 0
    get = lambda k: value(i, k)
    a, b = lambda: get(j), lambda: get(last)
    src = lambda: reg(i.op1_register)
    if op in ('comisd', 'comiss', 'ucomisd', 'ucomiss'):
        return floating(i, op, get(0), get(1))
    if op in ('ptest', 'testps', 'testpd'):
        ty = 'si'+str(n*8) if op == 'ptest' else op[-2:]
        args = ','.join(get(k) if op == 'ptest' else cast(get(k), n, ty) for k in (0,1))
        return f'xflags(c,STATUS,(u32){p}_testz_{ty}({args})*ZF|(u32){p}_testc_{ty}({args})*CF);'
    if op in ('movmskps', 'movmskpd', 'pmovmskb'):
        w = size(i, 1)
        v = 'epi8('+b()+')' if op == 'pmovmskb' else op[-2:]+'('+cast(b(),w,op[-2:])+')'
        return write(i, 0, f'(u32){mm(w)}_movemask_{v}')
    if op in ('cvtss2si', 'cvtsd2si', 'cvttss2si', 'cvttsd2si'):
        kind = 'ps' if 'ss' in op else 'pd'
        cvt = op[:-3]+'_si'+str(n*8)
        return guarded(write(i, 0, f'(u64)_mm_{cvt}({cast(b(),16,kind)})'))
    if op in ('pextrb', 'pextrw', 'pextrd', 'pextrq', 'extractps'):
        bits = 32 if op == 'extractps' else 8 << 'bwdq'.index(op[-1])
        return write(i, 0, f'(u{bits})_mm_extract_epi{bits}({b()},{imm & (128//bits-1)})')
    vec = Reg.is_xmm(i.op0_register) or Reg.is_ymm(i.op0_register)
    if not vec and op in ('movq','movd','movss','movsd','movlps','movhps','movhpd','movlpd'):
        return write(i, 0, src()+('.q[1]' if op.startswith('movh') else '.q[0]'))
    if not vec and op not in ('cvtps2ph','extracti128','extractf128','movups','movaps',
                             'movupd','movapd','movdqa','movdqu','movntdq','movntps','movntpd'):
        raise Refusal(m)
    dst = reg(i.op0_register) if vec else ''
    clear = f' memset({dst}.b+{n},0,{64-n});' if vex and vec else ''

    def put(v, ty='', fp=False):
        if ty:
            v = f'{p}_cast{ty}_si{width*8}({v})'
        if vec:
            out = dst+('.wide' if n == 32 else '.xmm')+'='+v+';'+clear
        elif n == 8:
            out = write(i, 0, f'(u64)_mm_cvtsi128_si64({v})')
        else:
            out = f'{p}_storeu_si{n*8}((__m{n*8}i*)c->map(c,{address(i)},{n},1),{v});'
        return guarded(out) if fp else out

    if op in ('protd', 'protq'):
        w = 32 if op == 'protd' else 64
        # Signed XOP counts rotate right when negative. Modulo lane width
        # the equivalent left count uses just the low five or six bits.
        setup = f'X64Vector x; x.xmm={get(1)}; '
        if imm is None:
            setup += f'X64Vector y; y.xmm={get(2)}; '
            count = f'y.{op[-1]}[l]'
        else:
            count = str(imm)
        return (setup+f'for(u32 l=0;l<{128//w};++l) {{ u32 s=(u32){count}&{w-1}; '
                f'u{w} v=x.{op[-1]}[l]; {dst}.{op[-1]}[l]=(v<<s)|(v>>((0u-s)&{w-1})); }}'+clear)
    if op.startswith('aes') or op=='pclmulqdq':
        if n==32:
            # Each 128-bit block is independent. Keep host ISA at AVX2 + AES/PCLMUL.
            fn = '_mm_clmulepi64_si128' if op=='pclmulqdq' else f'_mm_{op}_si128'
            ctl = f',{imm&17}' if op=='pclmulqdq' else ''
            setup = f'__m256i x={a()},y={b()}; '
            low = f'{fn}(_mm256_castsi256_si128(x),_mm256_castsi256_si128(y){ctl})'
            high = f'{fn}(_mm256_extracti128_si256(x,1),_mm256_extracti128_si256(y,1){ctl})'
            return setup+put(f'_mm256_set_m128i({high},{low})')
        if op=='pclmulqdq':
            return put(f'_mm_clmulepi64_si128({a()},{b()},{imm&17})')
        if op=='aesimc':
            return put(f'_mm_aesimc_si128({b()})')
        if op=='aeskeygenassist':
            return put(f'_mm_aeskeygenassist_si128({b()},{imm})')
        if op in ('aesenc','aesenclast','aesdec','aesdeclast'):
            return put(f'_mm_{op}_si128({a()},{b()})')
        raise Refusal(m)
    if op in ('movups','movaps','movupd','movapd','movdqu','movdqa','movd','lddqu',
              'movntps','movntpd','movntdq','movntdqa'):
        return put(b())
    if op == 'movq':
        return put(f'_mm_move_epi64({b()})')
    if op in ('movss', 'movsd') and last == 1:
        return put(b())
    if op in ('movlps','movhps','movhpd','movlpd','movhlps','movlhps','movss','movsd'):
        k = int(op in ('movhps','movhpd','movlhps'))
        lane = 'd' if op == 'movss' else 'q'
        return (f'X64Vector x,y; x.xmm={a()}; y.xmm={b()}; '
                f'x.{lane}[{k}]=y.{lane}[{int(op=="movhlps")}]; '+put('x.xmm'))
    if op in ('extractf128', 'extracti128'):
        return put(f'_mm256_extracti128_si256({b()},{imm&1})')
    if op in ('insertf128', 'inserti128'):
        return put(f'_mm256_inserti128_si256({a()},{b()},{imm&1})')
    if op in ('pmullq', 'psraq'):
        body = f'X64Vector x; x.{"wide" if n==32 else "xmm"}={b() if imm is not None else a()}; '
        if op == 'pmullq':
            body += f'X64Vector y; y.{"wide" if n==32 else "xmm"}={b()}; '
            v = 'x.q[l]*y.q[l]'
        else:
            count = str(imm) if imm is not None else f'(u64)_mm_cvtsi128_si64({b()})'
            body += f'u64 shift={count}; if(shift>63) shift=63; '
            v = '(u64)((s64)x.q[l]>>shift)'
        return body+f'for(u32 l=0;l<{n//8};++l) {dst}.q[l]={v};'+clear
    if op in ('pslldq','psrldq'):
        return put(f'{p}_{op[1:4]}i_si{n*8}({b()},{imm})')
    if op[:4] in ('psll', 'psrl', 'psra') and len(op)==5 and op[-1] in 'wdq':
        bits = 16 << 'wdq'.index(op[-1])
        if imm is not None:
            return put(f'{p}_{op[1:4]}i_epi{bits}({b() if vex else a()},{imm})')
        return put(f'{p}_{op[1:4]}_epi{bits}({a()},{b()})')
    if op in UNARY or op in BINARY:
        if op in UNARY:
            fn, args = UNARY[op], [b()]
        elif op == 'pblendvb':
            fn, args = BINARY[op], [a(), get(j+1), b() if vex else 'c->ymm[0].xmm']
        elif op.startswith('pinsr'):
            bits = 8 << 'bwdq'.index(op[-1])
            imm &= 128//bits-1
            fn, args = BINARY[op], [a(), f'(s{max(32,bits)}){read(i,last)}']
        else:
            fn, args = BINARY[op], [a(), b()]
        if imm is not None:
            args.append(str(imm))
        if n == 32:
            fn = fn.replace('si128','si256')
        return put(f'{p}_{fn}({",".join(args)})')
    if op in ('permd', 'permps'):
        return put(f'_mm256_permutevar8x32_epi32({b()},{a()})')
    if op in ('broadcastf128', 'broadcasti128'):
        return put(f'_mm256_broadcastsi128_si256({b()})')
    if op.startswith('cvt'):
        w = max(16,size(i,last))
        if op in ('cvtps2ph', 'cvtph2ps'):
            if op == 'cvtps2ph':
                return put(f'{mm(w)}_cvtps_ph({cast(b(),w,"ps")},{imm&7})', fp=True)
            return put(f'{p}_cvtph_ps({b()})','ps',True)
        kind = op[-2:]
        if op in ('cvtsi2ss','cvtsi2sd'):
            bits = size(i,last)*8
            ty = 'p'+kind[1]
            return put(f'_mm_cvtsi{bits}_{kind}({cast(a(),16,ty)},(s{bits}){read(i,last)})',ty,True)
        if op in ('cvtsd2ss','cvtss2sd'):
            ty, other = 'p'+kind[1], 'p'+op[4]
            return put(f'_mm_cvt{op[3:5]}_{kind}({cast(a(),16,ty)},{cast(b(),16,other)})',ty,True)
        if op in ('cvtdq2ps','cvtdq2pd','cvtps2pd','cvtpd2ps','cvtps2dq','cvtpd2dq','cvttps2dq','cvttpd2dq'):
            arg = b() if op[3:5]=='dq' else cast(b(),w,op[-5:-3])
            fn = op.replace('2','_').replace('dq','epi32')
            return put(f'{mm(max(n,w))}_{fn}({arg})','' if kind=='dq' else kind,True)
        raise Refusal(m)
    return real(i, op, j, last, imm, put)


def real(i, op, j, last, imm, put):
    n = size(i, 0)
    p = mm(n)
    suf = op[-2:]
    ty = 'pd' if suf.endswith('d') or op=='movddup' else 'ps'
    get = lambda k: cast(value(i,k),size(i,k),ty)
    if op in ('movddup','movsldup','movshdup','broadcastss','broadcastsd'):
        fn = {'movddup':'movedup_pd','movsldup':'moveldup_ps','movshdup':'movehdup_ps',
              'broadcastss':'broadcastss_ps','broadcastsd':'broadcastsd_pd'}[op]
        return put(f'{p}_{fn}({get(last)})',ty)
    if suf not in ('ss','sd','ps','pd'):
        raise Refusal(op)
    root = op[:-2]
    if op == 'fmaddps' and i.op_count == 4:
        # Snapshot both possible memory positions once. Host FMA3 fuses the
        # product and addend under guest MXCSR without an intermediate rounding.
        args = f'{get(1)},b={get(2)},d={get(3)}'
        v = ordered_nan(f'{p}_fmadd_ps(a,b,d)',suf,n,'a','b')
        return f'__m{n*8} a={args}; '+put(v,ty,True)
    if root.startswith(('fm','fnm')) and root[-3:] in ('132','213','231'):
        fn = root[:-3]
        if fn not in ('fmadd','fmsub','fnmadd','fnmsub','fmaddsub','fmsubadd'):
            raise Refusal(op)
        terms = [get(int(x)-1) for x in root[-3:]]
        # One load serves the operation and the NaN priority, which is the same for memory.
        load = ''
        if i.op2_kind==K.MEMORY:
            load = f'__m{8*max(16,n)}i src={value(i,2)}; '
            terms = [cast('src',n,ty) if x=='3' else t for x,t in zip(root[-3:],terms)]
        v = ordered_nan(f'{p}_{fn}_{suf}({",".join(terms)})',suf,n,*terms)
        if suf.startswith('s') and root[-3]!='1':
            v = f'_mm_move_{suf}({get(0)},{v})'
        return load+put(v,ty,True)
    if root not in ('add','sub','mul','div','min','max','sqrt','rsqrt','rcp','cmp','round',
                    'blend','blendv','hadd','hsub','addsub','dp','insert','shuf','permil'):
        raise Refusal(op)
    args = [get(j),get(last)]
    if root in ('rsqrt','rcp','sqrt','round') and suf.startswith('p'):
        args = [get(last)]
    if root in ('rsqrt','rcp','sqrt') and suf=='ss':
        return put(f'_mm_move_ss({get(j)},_mm_{root}_ss({get(last)}))',ty,True)
    if root=='insert' and i.op_kind(last)==K.MEMORY:
        imm &= 63
    if root=='blendv':
        args = [get(j),get(j+1),get(last) if j else cast('c->ymm[0].xmm',16,ty)]
    if root=='permil':
        if imm is None:
            return put(f'{p}_permutevar_{ty}({get(j)},{value(i,last)})',ty)
        if ty == 'pd':
            imm &= (1 << (n//8))-1
        root, args = 'permute', [get(last)]
    if imm is not None:
        bits = {'cmp':5,'round':4,'shuf':n//8 if ty=='pd' else 8,'blend':n//(8 if ty=='pd' else 4)}
        args.append(str(imm & ((1<<bits.get(root,8))-1)))
    if root == 'shuf':
        root = 'shuffle'
    expr = f'{p}_{root}_{suf}({",".join(args)})'
    if root in ('add','mul'):
        expr = ordered_nan(expr,suf,n,args[0])
    return put(expr,ty,True)
