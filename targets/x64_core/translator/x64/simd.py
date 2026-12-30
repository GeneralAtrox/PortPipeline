"""Legacy XMM forms. Scalar loads zero unused bits, register moves merge."""
import re

from .decode import Reg, K, size
from .operands import read, write, address, Refusal

INTEGER = {
    'pxor': 'xor_si128', 'pand': 'and_si128', 'pandn': 'andnot_si128', 'por': 'or_si128',
    'pmullw': 'mullo_epi16', 'pmulhw': 'mulhi_epi16', 'pmulhuw': 'mulhi_epu16',
    'pmuludq': 'mul_epu32', 'pmaddwd': 'madd_epi16', 'packuswb': 'packus_epi16',
    'packssdw': 'packs_epi32', 'packsswb': 'packs_epi16',
    'movlhps': 'unpacklo_epi64', 'unpcklpd': 'unpacklo_epi64', 'unpckhpd': 'unpackhi_epi64',
    'unpcklps': 'unpacklo_epi32', 'unpckhps': 'unpackhi_epi32'}
for suffix, bits in zip(('bw', 'wd', 'dq', 'qdq'), (8, 16, 32, 64)):
    for half in ('lo', 'hi'):
        INTEGER['punpck'+half[0]+suffix] = f'unpack{half}_epi{bits}'
    for op in ('add', 'sub', 'cmpeq', 'cmpgt'):
        if op in ('add', 'sub') or bits < 64:
            INTEGER['p'+op+suffix[0]] = f'{op}_epi{bits}'
for suffix in ('ps', 'pd'):
    for op in ('xor', 'or', 'and', 'andn'):
        INTEGER[op+suffix] = INTEGER['p'+op]


def xmm(r):
    if not Reg.is_xmm(r) or Reg.number(r) >= 16:
        raise Refusal('simd-register')
    return f'c->ymm[{Reg.number(r)}]'


def source(i):
    if i.op1_kind == K.MEMORY:
        n = size(i, 1)
        if n == 16:
            return f'_mm_loadu_si128((const __m128i*)c->map(c,{address(i)},16,0))'
        if n not in (4, 8):
            raise Refusal('simd-width')
    if Reg.is_xmm(i.op1_register):
        return xmm(i.op1_register)+'.xmm'
    return f'_mm_cvtsi64_si128((s64){read(i,1)})'


def simd(i, m):
    if m.startswith('v'):
        raise Refusal(m)
    if i.op0_kind == K.MEMORY:
        src = xmm(i.op1_register)
        if m in ('movups', 'movaps', 'movdqu', 'movdqa', 'movapd', 'movupd'):
            return f'_mm_storeu_si128((__m128i*)c->map(c,{address(i)},16,1),{src}.xmm);'
        if m in ('movss', 'movsd', 'movd', 'movq', 'movhps', 'movhpd', 'movlps', 'movlpd'):
            return write(i, 0, src+('.q[1]' if m.startswith('movh') else '.q[0]'))
        raise Refusal(m)
    if m == 'pinsrw':
        dst = xmm(i.op0_register)+'.xmm'
        return f'{dst}=_mm_insert_epi16({dst},(int)(u16){read(i,1)},{i.immediate8 & 7});'
    b = source(i)
    if not Reg.is_xmm(i.op0_register):
        if m in ('movq', 'movd'):
            return write(i, 0, xmm(i.op1_register)+'.q[0]')
        if m in ('movmskps', 'movmskpd', 'pmovmskb'):
            value = {'movmskps': f'_mm_movemask_ps(_mm_castsi128_ps({b}))',
                     'movmskpd': f'_mm_movemask_pd(_mm_castsi128_pd({b}))',
                     'pmovmskb': f'_mm_movemask_epi8({b})'}[m]
            return write(i, 0, f'(u32){value}')
        if m == 'pextrw':
            return write(i, 0, f'(u32)_mm_extract_epi16({b},{i.immediate8 & 7})')
        if m in ('cvttss2si', 'cvttsd2si', 'cvtss2si', 'cvtsd2si'):
            kind = 'ps' if 'ss' in m else 'pd'
            op = m[:-5]+m[-5:-3]+'_'+m[-2:]+str(size(i, 0)*8)
            return guarded(write(i, 0, f'(u64)_mm_{op}(_mm_castsi128_{kind}({b}))'))
        raise Refusal(m)
    dst = xmm(i.op0_register)
    a = dst+'.xmm'
    if m in ('movups', 'movaps', 'movdqa', 'movdqu', 'movapd', 'movupd', 'movd'):
        return f'{a}={b};'
    if m == 'movq':
        return f'{a}=_mm_move_epi64({b});'
    if m in ('movss', 'movsd'):
        if i.op1_kind == K.MEMORY:
            return f'{a}={b};'
        # Whole-register merges. Lane writes through the union force a spill.
        kind = 'ps' if m == 'movss' else 'pd'
        return (f'{a}=_mm_cast{kind}_si128(_mm_move_{m[3:]}(_mm_castsi128_{kind}({a}),'
                f'_mm_castsi128_{kind}({b})));')
    if m in ('movhps', 'movhpd', 'movlps', 'movlpd'):
        return f'{a}=_mm_insert_epi64({a},(s64){read(i,1)},{int(m[3]=="h")});'
    if m == 'movhlps':
        return f'{a}=_mm_unpackhi_epi64({b},{a});'
    if m in INTEGER:
        return f'{a}=_mm_{INTEGER[m]}({a},{b});'
    if m in ('pshufd', 'pshufhw', 'pshuflw'):
        op = {'pshufd': 'shuffle_epi32', 'pshufhw': 'shufflehi_epi16', 'pshuflw': 'shufflelo_epi16'}[m]
        return f'{a}=_mm_{op}({b},{i.immediate8});'
    if m == 'shufps':
        return f'{a}=_mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps({a}),_mm_castsi128_ps({b}),{i.immediate8}));'
    if m in ('pslldq', 'psrldq'):
        return f'{a}=_mm_{m[1:4]}i_si128({a},{i.immediate8});'
    if m[:4] in ('psll', 'psrl', 'psra') and m[-1] in 'wdq':
        bits = {'w': 16, 'd': 32, 'q': 64}[m[-1]]
        return f'{a}=_mm_{m[1:4]}_epi{bits}({a},{b});'
    return floating(i, m, a, b)


# Only the arithmetic intrinsic needs a fault boundary. Keep loads, casts,
# lane merges and NaN priority repairs outside the native exception scope.
ARITH = re.compile(r'\b(xsse_\w+|_mm(?:256)?_(?:cvt(?!si64_si128|si128_si64)\w+|'
                   r'(?:add|sub|mul|div|hadd|hsub|addsub|min|max|sqrt|round|cmp|dp|f\w+)_[sp][sd]))\(')


def guarded(body):
    body = ARITH.sub(r'XFP(c->fp.mxcsr,\1,', body)
    return 'u32 saved=xmx_enter(c); '+body+' xmx_leave(c,saved);'


def ordered_nan(expr, suffix, n, *operands):
    """Restore left-to-right multiplicand priority after host commutation.
    Select on integer bits so sNaNs raise only through the actual arithmetic.
    For scalar operations only the low lane participates.
    """
    ty = 'p'+suffix[-1]
    for src in reversed(operands):
        expr = f'xnan_{n}_{ty}({src},{expr})'
    if suffix.startswith('s'):
        expr = f'_mm_move_{suffix}({operands[0]},{expr})'
    return expr


def floating(i, m, a, b):
    if m in ('comisd', 'ucomisd', 'comiss', 'ucomiss'):
        kind = 'pd' if m.endswith('d') else 'ps'
        return guarded(f'xflags(c,STATUS,xsse_{m}(_mm_castsi128_{kind}({a}),_mm_castsi128_{kind}({b})));')
    kind = 'pd' if m.endswith('d') else 'ps'
    left = f'_mm_castsi128_{kind}({a})'
    right = f'_mm_castsi128_{kind}({b})'
    if m[:3] == 'cvt':
        if m in ('cvtsi2ss', 'cvtsi2sd'):
            bits = 8*size(i, 1)
            v = f'_mm_cvtsi{bits}_{m[-2:]}({left},(s{bits}){read(i,1)})'
        elif m in ('cvtss2sd', 'cvtsd2ss'):
            src = 'ps' if kind == 'pd' else 'pd'
            v = f'_mm_cvt{m[3:5]}_{m[-2:]}({left},_mm_castsi128_{src}({b}))'
        elif m in ('cvtdq2pd', 'cvtdq2ps'):
            v = f'_mm_cvtepi32_{kind}({b})'
        elif m in ('cvtps2pd', 'cvtpd2ps'):
            v = f'_mm_cvt{m[3:5]}_{kind}(_mm_castsi128_{m[3:5]}({b}))'
        elif m in ('cvttps2dq', 'cvttpd2dq', 'cvtps2dq', 'cvtpd2dq'):
            return guarded(f'{a}=_mm_{m[:-3]}_epi32(_mm_castsi128_{m[-5:-3]}({b}));')
        else:
            raise Refusal(m)
    elif m[-2:] in ('sd', 'ss', 'pd', 'ps') and m[:-2] in (
            'add', 'sub', 'mul', 'div', 'sqrt', 'min', 'max', 'cmp'):
        op, suffix = m[:-2], m[-2:]
        if op == 'cmp':
            v = f'_mm_cmp_{suffix}({left},{right},{i.immediate8 & 7})'
        elif m in ('sqrtps', 'sqrtpd'):
            v = f'_mm_sqrt_{suffix}({right})'
        elif m == 'sqrtss':
            v = f'_mm_move_ss({left},_mm_sqrt_ss({right}))'
        elif op in ('add', 'mul'):
            v = f'xsse_{op}_{suffix}({left},{right})'
        else:
            v = f'_mm_{op}_{suffix}({left},{right})'
    else:
        raise Refusal(m)
    return guarded(f'{a}=_mm_cast{kind}_si128({v});')


def x87(i, m):
    trans = dict(f2xm1=0xf0, fyl2x=0xf1, fptan=0xf2, fpatan=0xf3,
                 fyl2xp1=0xf9, fsincos=0xfb, fsin=0xfe, fcos=0xff)
    if m in trans:
        return f'xb_ftrans(&c->fp,{trans[m]});'
    if m in ('fucompp', 'fcompp'):
        return f'xb_fcom_st(&c->fp,1,{int(m=="fucompp")}); xb_fpop(&c->fp); xb_fpop(&c->fp);'
    if m in ('fxsave', 'fxrstor', 'fxsave64', 'fxrstor64'):
        return (f'if(!xfxstate(c,{address(i)},{int(m.startswith("fxrstor"))},{int(m.endswith("64"))})) '
                f'{{ xtrap(c,0x{i.ip:x}ull,13); return; }}')
    if m in ('fbld', 'fbstp'):
        return f'x{m}(c,{address(i)});'
    if m == 'fisttp':
        bits = size(i,0)*8
        return (f'u32 old=c->fp.fcw; c->fp.fcw|=0xc00; u64 v=xb_fist(&c->fp,{bits}); '
                'c->fp.fcw=old; '+write(i,0,'v')+' xb_fpop(&c->fp);')
    if m == 'fcmove':
        reg = Reg.number(i.op1_register)
        return f'if(c->flags&ZF) {{ xb_fxch(&c->fp,{reg}); xb_fstst(&c->fp,{reg}); }}'
    if m == 'fnstsw':
        return write(i, 0, 'xb_fnstsw(&c->fp)')
    if m in ('fcomi','fucomi','fcomip','fucomip'):
        pop = ' xb_fpop(&c->fp);' if m.endswith('p') else ''
        return f'xflags(c,STATUS,xb_fcomi(&c->fp,{Reg.number(i.op1_register)},{int(m[1]=="u")}));'+pop
    if m in ('fcom', 'fcomp') and i.op0_kind == K.MEMORY:
        w = size(i,0)*8
        return f'xb_fcom_m{w}(&c->fp,(u{w}){read(i,0)});'+(' xb_fpop(&c->fp);' if m=='fcomp' else '')
    if m in ('fnclex', 'fninit', 'fabs', 'fchs', 'fsqrt', 'ftst', 'frndint', 'fxam', 'fprem', 'fprem1', 'fscale', 'fxtract'):
        return f'xb_{m}(&c->fp);'
    constants = ('fld1', 'fldl2t', 'fldl2e', 'fldpi', 'fldlg2', 'fldln2', 'fldz')
    if m in constants:
        return f'xb_fldc(&c->fp,{constants.index(m)});'
    if m == 'fxch':
        return f'xb_fxch(&c->fp,{Reg.number(i.op1_register or i.op0_register)});'
    if m in ('fld', 'fst', 'fstp', 'fild', 'fist', 'fistp', 'fldcw', 'fnstcw'):
        pop = ' xb_fpop(&c->fp);' if m.endswith('p') else ''
        n = size(i, 0)
        if Reg.is_st(i.op0_register):
            return f'xb_{m[:3]}st(&c->fp,{Reg.number(i.op0_register)});'+pop
        if n == 10:
            addr = address(i)
            if m == 'fld':
                return f'u64 a={addr}; xb_fld80(&c->fp,xread(c,a,8),(u32)xread(c,a+8,2));'
            return f'XbF80 t=xb_fst80(&c->fp); u64 a={addr}; xwrite(c,a,8,t.sig); xwrite(c,a+8,2,t.se);'+pop
        if m == 'fldcw':
            return f'xb_fldcw(&c->fp,(u32){read(i,0)});'
        if m == 'fnstcw':
            return write(i, 0, 'c->fp.fcw')
        if m == 'fild':
            return f'xb_fild(&c->fp,(s{n*8}){read(i,0)});'
        if m == 'fld':
            return f'xb_fld{n*8}(&c->fp,(u{n*8}){read(i,0)});'
        v = f'xb_fist(&c->fp,{n*8})' if m.startswith('fi') else f'xb_fst{n*8}(&c->fp)'
        return write(i, 0, v)+pop
    op = m.removesuffix('p')
    if op in ('fadd', 'fsub', 'fsubr', 'fmul', 'fdiv', 'fdivr'):
        prefix = 'XB_'+op.upper()
        if i.op0_kind == K.MEMORY:
            bits = size(i, 0)*8
            return f'xb_fop_m{bits}(&c->fp,{prefix},(u{bits}){read(i,0)});'
        return (f'xb_fop_st(&c->fp,{prefix},{Reg.number(i.op0_register)},{Reg.number(i.op1_register)});'
                + (' xb_fpop(&c->fp);' if op != m else ''))
    raise Refusal(m)
