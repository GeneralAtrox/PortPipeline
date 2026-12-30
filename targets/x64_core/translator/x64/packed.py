"""Intrinsic names for lane-local operations and checked sparse memory accesses."""
from .simd import INTEGER
from .decode import Reg, K, size
from .operands import Refusal, address, read

BINARY = dict(INTEGER, pmulld='mullo_epi32', pmuldq='mul_epi32', pshufb='shuffle_epi8',
              pmaddubsw='maddubs_epi16', pmulhrsw='mulhrs_epi16', psadbw='sad_epu8',
              packusdw='packus_epi32', pcmpeqq='cmpeq_epi64', pcmpgtq='cmpgt_epi64',
              phaddsw='hadds_epi16', phsubsw='hsubs_epi16', pblendvb='blendv_epi8',
              pblendw='blend_epi16', pblendd='blend_epi32', palignr='alignr_epi8',
              mpsadbw='mpsadbw_epu8', perm2i128='permute2x128_si256',
              perm2f128='permute2x128_si256', pinsrb='insert_epi8', pinsrw='insert_epi16',
              pinsrd='insert_epi32', pinsrq='insert_epi64')
UNARY = dict(pshufd='shuffle_epi32', pshufhw='shufflehi_epi16', pshuflw='shufflelo_epi16',
             phminposuw='minpos_epu16', permq='permute4x64_epi64', permpd='permute4x64_epi64')
for s, bits in zip('bwdq', (8, 16, 32, 64)):
    UNARY['pbroadcast'+s] = f'broadcast{ s }_epi{bits}'
    if bits <= 32:
        UNARY['pabs'+s] = f'abs_epi{bits}'
        BINARY['psign'+s] = f'sign_epi{bits}'
        for op in ('min', 'max'):
            for sign, ty in [('u', 'epu'), ('s', 'epi')]:
                BINARY['p'+op+sign+s] = f'{op}_{ty}{bits}'
    if bits <= 16:
        BINARY['pavg'+s] = f'avg_epu{bits}'
        for op in ('add', 'sub'):
            BINARY[f'p{op}s{s}'] = f'{op}s_epi{bits}'
            BINARY[f'p{op}us{s}'] = f'{op}s_epu{bits}'
    if bits in (16, 32):
        for op in ('add', 'sub'):
            BINARY['ph'+op+s] = f'h{op}_epi{bits}'
    if bits >= 32:
        for op in ('sll', 'srl', 'sra'):
            if bits == 32 or op != 'sra':
                BINARY['p'+op+'v'+s] = f'{op}v_epi{bits}'
    for to, width in zip('wdq', (16, 32, 64)):
        if width > bits:
            for ext, ty in [('sx', 'epi'), ('zx', 'epu')]:
                UNARY['pmov'+ext+s+to] = f'cvt{ty}{bits}_epi{width}'


def reg(r):
    if not (Reg.is_xmm(r) or Reg.is_ymm(r)) or Reg.number(r) >= 16:
        raise Refusal('vector register')
    return f'c->ymm[{Reg.number(r)}]'


def mmx(i, op):
    """MMX and SSSE3 64-bit forms alias the physical x87 register file."""
    dst = f'c->fp.st[{Reg.number(i.op0_register)}]'
    if i.op1_kind in (K.MEMORY, K.IMMEDIATE8):
        b = read(i,1)
    else:
        b = f'c->fp.st[{Reg.number(i.op1_register)}].sig'
    a = f'{dst}.sig'
    if op == 'movdq2q':
        result = reg(i.op1_register)+'.q[0]'
    elif op in ('paddb','paddd'):
        result = f'xb_pop(XB_PADD,{8 if op=="paddb" else 32},{a},{b})'
    elif op == 'pshufw':
        result = f'xb_lo(_mm_shufflelo_epi16(xb_m64({b}),{i.immediate8}))'
    elif op in ('pmullw', 'pmulhw', 'psubw', 'paddw', 'paddsw'):
        kind = op.removesuffix('w').upper()
        result = f'xb_pop(XB_{kind},16,{a},{b})'
    elif op in ('pxor','pand','por'):
        binary = {'pxor':'^','pand':'&','por':'|'}[op]
        result = f'{a}{binary}({b})'
    elif op in ('psraw','psrad','psrlw','psrld','psrlq','psllw','pslld','psllq'):
        kind = {'psrl':0,'psra':1,'psll':2}[op[:4]]
        width = {'w':16,'d':32,'q':64}[op[-1]]
        result = f'xb_psh({kind},{width},{a},{b})'
    elif op == 'packuswb':
        result = f'xb_pack(16,1,{a},{b})'
    elif op.startswith(('punpckh', 'punpckl')) and op[7:] in ('bw', 'wd', 'dq'):
        width = {'bw':8, 'wd':16, 'dq':32}[op[7:]]
        result = f'xb_punpck({width},{int(op[6]=="h")},{a},{b})'
    elif op == 'pshufb':
        result = f'xb_pshufb({a},0,{b},7)'
    elif op == 'palignr':
        both = f'_mm_unpacklo_epi64(xb_m64({b}),xb_m64({a}))'
        result = f'xb_lo(_mm_srli_si128({both},{i.immediate8}))'
    elif op.startswith(('phadd','phsub')):
        both = f'_mm_unpacklo_epi64(xb_m64({a}),xb_m64({b}))'
        result = f'xb_lo(_mm_{BINARY[op]}({both},_mm_setzero_si128()))'
    elif op in ('pabsb','pabsw','pabsd'):
        result = f'xb_lo(_mm_{UNARY[op]}(xb_m64({b})))'
    elif op in ('psadbw','pmaddubsw','pmulhrsw','psignb','psignw','psignd','psubsw','pmaddwd'):
        result = f'xb_lo(_mm_{BINARY[op]}(xb_m64({a}),xb_m64({b})))'
    else:
        raise Refusal('mmx:'+op)
    return f'{a}={result}; {dst}.se=65535; c->fp.ftop=c->fp.fempty=0;'


def sparse(i, m):
    """No map call for inactive mask lanes. Snapshot effective addresses before writes."""
    gather = 'gather' in m
    store = i.op0_kind == K.MEMORY
    vec = reg(i.op2_register if store else i.op0_register)
    mask = reg(i.op2_register if gather else i.op1_register)
    w = 8 if m.endswith(('pd', 'q')) else 4
    n = size(i, 2 if store else 0)//w
    if gather:
        idx = i.memory_index
        k = 8 if m.split('gather')[1][0] == 'q' else 4
        n = min(n, Reg.size(idx)//k)
        if len({Reg.number(r) for r in (idx, i.op0_register, i.op2_register)}) != 3:
            raise Refusal('aliased gather')
        clone = i.copy()
        clone.memory_index = 0
        base = address(clone)
        j = 'q' if k == 8 else 'd'
        offset = f'(u64)(s64)(s{k*8}){reg(idx)}.{j}[l]*{i.memory_index_scale}'
    else:
        base = address(i)
        offset = f'l*{w}'
    field = 'q' if w == 8 else 'd'
    v, bit = f'{vec}.{field}[l]', f'{mask}.{field}[l]'
    body = f'u64 base={base}; for(u32 l=0;l<{n};++l) {{ if({bit}>>{8*w-1}) {{ '
    if store:
        return body+f'xwrite(c,base+{offset},{w},{v}); }} }}'
    body += f'{v}=(u{8*w})xread(c,base+{offset},{w}); '
    body += f'{bit}=0; }} }}' if gather else f'}} else {v}=0; }}'
    if n*w < 64:
        body += f' memset((u8*)&{vec}+{n*w},0,{64-n*w});'
    if gather:
        body += f' memset(&{mask},0,64);'
    return body
