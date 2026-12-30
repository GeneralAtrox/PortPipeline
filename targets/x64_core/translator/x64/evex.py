"""Portable SIMD lowering for the EVEX, mask and SHA forms in the Win64 census."""
from .decode import Reg, K, R, size
from .evex_lanes import LANES, lanes, scalar_fp
from .evex_data import data_op
from .operands import read, write, address, lit, Refusal

SHA = set('sha1rnds4 sha1nexte sha1msg1 sha1msg2 sha256rnds2 sha256msg1 sha256msg2'.split())
MASK = set('kmovb kmovw kmovd kmovq kortestb kortestw kortestd kortestq ktestb ktestw ktestd ktestq kandw kxnorw kxorw knotb knotw kandb korb kxorb kshiftlb kshiftrb kandnb kandnw kxnorb korw'.split())
MOVES = {'vmovdqa64':8, 'vmovdqu64':8, 'vmovdqu32':4, 'vmovdqu8':1, 'vmovdqu16':2, 'vmovups':4,
         'vmovaps':4, 'vmovntdq':4, 'vmovupd':8, 'vmovapd':8, 'vmovdqa32':4}
WIDTH = {m:w for w,ops in [
    (1, 'vpcmpeqb vpshufb'),
    (2, 'vpmaddubsw'),
    (4, 'vpxord vpaddd vpternlogd vpmaddwd vpdpbusd vpslld vpshufd '
        'vaddps vsubps vmulps vfmadd231ps vcvtdq2ps vpbroadcastd vbroadcastss '
        'vpmovqd vextracti32x4 vinserti32x4'),
    (8, 'vpxorq vporq vpmaxsq vpmaxuq vpaddq vpternlogq vpsadbw vpsrlq vpbroadcastq vextracti64x4 vinserti64x4'),
    (16, 'vpclmulqdq')] for m in ops.split()}


def z(r):
    if not Reg.is_vector_register(r):
        raise Refusal('evex-vector')
    return f'c->zmm[{Reg.number(r)}]'


def k(r):
    return f'c->k[{Reg.number(r)}]'


def extension(i, m):
    if m in SHA:
        src = f'c->map(c,{address(i)},16,0)' if i.op1_kind == K.MEMORY else z(i.op1_register)+'.b'
        return f'xsha(c,X_{m.upper()},{Reg.number(i.op0_register)},{src},{i.immediate8});'
    a, b = i.op0_register, i.op1_register
    if m.startswith('kmov'):
        w = 1 << 'bwdq'.index(m[-1])
        v = f'(u{w*8})'+(k(b) if Reg.is_k(b) else
                          f'xread(c,{address(i)},{w})' if i.op1_kind==K.MEMORY else read(i,1))
        if Reg.is_k(a):
            return f'{k(a)}={v};'
        if i.op0_kind == K.MEMORY:
            return f'xwrite(c,{address(i)},{w},{v});'
        return write(i,0,v)
    if m.startswith(('kortest','ktest')):
        mask = lit((1 << (8 << 'bwdq'.index(m[-1])))-1)
        if m.startswith('kortest'):
            return (f'u64 v=({k(a)}|{k(b)})&{mask}; '
                    f'xflags(c,STATUS,!v?ZF:v=={mask}?CF:0);')
        return (f'u64 a={k(a)}, b={k(b)}&{mask}; '
                'xflags(c,STATUS,((a&b)?0:ZF)|((~a&b)?0:CF));')
    bits = 8 if m.endswith('b') else 16
    if m.startswith('knot'):
        return f'{k(a)}=(u{bits})~{k(b)};'
    if m in ('kshiftlb','kshiftrb'):
        op = '<<' if m=='kshiftlb' else '>>'
        return f'{k(a)}=(u8)((u8){k(b)}{op}{i.immediate8});' if i.immediate8<8 else f'{k(a)}=0;'
    op = '&' if m.startswith('kand') else '|' if m.startswith('kor') else '^'
    inv = '~' if m.startswith('kxnor') else ''
    left = ('~' if m.startswith('kandn') else '')+k(b)
    return f'{k(a)}=(u{bits}){inv}({left}{op}{k(i.op2_register)});'


def scatter(i, mask, w):
    # VSIB sign-extends each index before scaling. Address-size wrapping
    # happens after indexing but before the segment base is added.
    idx, src = z(i.memory_index), z(i.op1_register)
    count = size(i,1)//w
    field = 'q' if w==8 else 'd'
    base = i.copy()
    base.memory_index = 0
    offset = f'base+(u64)(s64)(s32){idx}.d[j]*{i.memory_index_scale}'
    if Reg.is_gpr32(i.memory_base) or (not i.memory_base and i.memory_displ_size==4):
        offset = f'(u32)({offset})'
    seg = {R.FS:'c->fs_base+', R.GS:'c->gs_base+'}.get(i.memory_segment,'')
    return (f'u64 base={address(base,lea=True)}; {mask}&={lit((1<<count)-1)}; '
            f'for(u32 j=0;j<{count};++j) {{ u64 bit=1ull<<j; if({mask}&bit) {{ '
            f'xwrite(c,{seg}{offset},{w},{src}.{field}[j]); {mask}&=~bit; }} }}')


def scalar_move(i, m, mask, zero):
    store = i.op0_kind==K.MEMORY
    a = z(i.op1_register if store else i.op0_register)
    w = 4 if m=='vmovss' else 8
    high = int(m=='vmovhpd')
    field = 'd' if w==4 else 'q'
    if store:
        condition = f'if({mask}&1) ' if i.has_op_mask else ''
        return condition+f'xwrite(c,{address(i)},{w},{a}.{field}[{high}]);'
    # Memory loads clear the rest of XMM. Three-operand copies take the
    # unmasked portion from src1 even when the low scalar lane is inactive.
    src = z(i.op1_register) if i.op_count==3 else '{0}'
    val = (z(i.op2_register)+'.'+field+'[0]' if i.op2_kind==K.REGISTER and i.op_count==3
           else f'(u{w*8})xread(c,{address(i)},{w})')
    other = '0' if zero else f'{a}.{field}[0]'
    return (f'X64Vector r={src}; r.{field}[{high}]=({mask}&1)?{val}:{other}; '
            f'xev_commit(&{a},&r,16,{w},UINT64_MAX,0);')


def evex(i, m):
    if m in ('vucomiss','vucomisd','vcvtsi2ss','vcvttss2si'):
        return scalar_fp(i,m,z)
    if m not in LANES and (i.rounding_control or i.suppress_all_exceptions):
        raise Refusal('evex-rounding')
    a, b = i.op0_register, i.op1_register
    store = i.op0_kind == K.MEMORY
    mask = k(i.op_mask) if i.has_op_mask else 'UINT64_MAX'
    zero = int(i.zeroing_masking)
    n = size(i,0)
    if m in ('vscatterdps','vscatterdpd'):
        return scatter(i,mask,8 if m=='vscatterdpd' else 4)
    if m in ('vmovss','vmovsd','vmovhpd','vmovlpd'):
        return scalar_move(i,m,mask,zero)
    if m in LANES:
        return lanes(i,m,k(a) if Reg.is_k(a) else None if store else z(a),z,mask,zero)
    extra = data_op(i,m,z,mask,zero)
    if extra:
        return extra
    if m=='vmovd':
        if Reg.is_xmm(a):
            return f'u32 v=(u32){read(i,1)}; memset(&{z(a)},0,64); {z(a)}.d[0]=v;'
        return write(i,0,z(b)+'.d[0]')
    if m in MOVES:
        w = MOVES[m]
        if store or i.op1_kind==K.MEMORY:
            r = z(b if store else a)
            aligned = int(m in ('vmovdqa64','vmovdqa32','vmovaps','vmovapd','vmovntdq'))
            return (f'if(!xev_move(c,&{r},{address(i)},{n},{w},{mask},{zero},{int(store)},'
                    f'{aligned},{lit(i.ip)})) return;')
        return f'xev_commit(&{z(a)},&{z(b)},{n},{w},{mask},{zero});'
    if m not in WIDTH or store:
        raise Refusal('evex:'+m)
    w = WIDTH[m]
    compare = Reg.is_k(a)
    if compare:
        n = size(i,1)
    if m=='vpmovqd':
        n = size(i,1)//2
    imm = i.op_kind(i.op_count-1)==K.IMMEDIATE8
    last = i.op_count-1-int(imm)
    arg = i.immediate8 if imm else 0
    if m=='vextracti32x4':
        arg &= size(i,1)//16-1
    if m=='vpsrlq' and not imm:
        raise Refusal('evex:'+m)
    broadcast = m in ('vpbroadcastq','vpbroadcastd','vbroadcastss') or i.is_broadcast
    prefix = ''
    if i.op_kind(last)==K.MEMORY:
        if i.has_op_mask and m in ('vpshufd','vinserti32x4','vinserti64x4'):
            raise Refusal('evex-masked-permutation')
        length = w if broadcast else size(i,last)
        prefix = (f'X64Vector mem={{0}}; xev_load(c,&mem,{address(i)},{length},{w},'
                  f'{mask},{int(broadcast)},{n}); ')
        rhs = '&mem'
    elif Reg.is_gpr(i.op_register(last)):
        prefix = f'X64Vector mem={{0}}; mem.q[0]={read(i,last)}; '
        rhs = '&mem'
    else:
        rhs = '&'+z(i.op_register(last))
    lhs = '&'+z(b) if last==2 else rhs
    dst = 'NULL' if compare else '&'+z(a)
    if m=='vpmaxuq':
        # Stage the result before committing, since the destination can alias either input.
        lane = '0' if broadcast else 'j'
        return prefix + (f'X64Vector r={{0}}; for(u32 j=0;j<{n//8};++j) {{ '
                         f'u64 x={z(b)}.q[j], y=({rhs})->q[{lane}]; r.q[j]=x>y?x:y; }} '
                         f'xev_commit({dst},&r,{n},8,{mask},{zero});')
    call = (f'xev_op(c,X_{m.upper()},{dst},{lhs},{rhs},{n},{w},{arg},'
            f'{mask},{zero},{int(broadcast)});')
    return prefix + (k(a)+'=' if compare else '') + call
