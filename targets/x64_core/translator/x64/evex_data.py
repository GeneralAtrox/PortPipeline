"""EVEX element width changes, scalar transfers, and restartable VSIB reads."""
from .decode import Reg, K, R, size
from .operands import read, write, address, lit, Refusal


def gather(i,m,z,mask):
    idx = i.memory_index
    if Reg.number(idx)==Reg.number(i.op0_register) or not i.has_op_mask:
        raise Refusal('invalid gather')
    iw = 8 if m in ('vpgatherqd','vgatherqps','vgatherqpd') else 4
    w = 8 if m in ('vgatherdpd','vgatherqpd') else 4
    count = min(Reg.size(idx)//iw,size(i,0)//w)
    base = i.copy()
    base.memory_index = 0
    field = 'q' if w==8 else 'd'
    index = z(idx)+('.q[j]' if iw==8 else '.d[j]')
    offset = f'base+(u64)(s64)(s{iw*8}){index}*{i.memory_index_scale}'
    if Reg.is_gpr32(i.memory_base) or (not i.memory_base and i.memory_displ_size==4):
        offset = f'(u32)({offset})'
    seg = {R.FS:'c->fs_base+', R.GS:'c->gs_base+'}.get(i.memory_segment,'')
    dst = z(i.op0_register)
    high = f'memset({dst}.b+{count*w},0,{64-count*w});' if count*w<64 else ''
    return (f'u64 base={address(base,lea=True)}; {mask}&={lit((1<<count)-1)}; {high} '
            f'for(u32 j=0;j<{count};++j) {{ u64 bit=1ull<<j; if({mask}&bit) {{ '
            f'{dst}.{field}[j]=(u{w*8})xread(c,{seg}{offset},{w}); {mask}&=~bit; }} }}')


def resize(i,m,z,mask,zero):
    src,w = ['bwdq'.index(x) for x in m[-2:]]
    src,w = 1<<src,1<<w
    shrink = src>w
    n = size(i,1)//src*w if shrink else size(i,0)
    pos = 'bwdq'[src.bit_length()-1]
    out = 'bwdq'[w.bit_length()-1]
    setup = 'X64Vector r={0}; '
    if i.op1_kind==K.MEMORY:
        setup += (f'X64Vector mem={{0}}; xev_load(c,&mem,{address(i)},{n//w*src},'
                  f'{src},{mask},0,{n//w*src}); ')
        v = 'mem'
    else:
        v = z(i.op1_register)
    sign = f'(s{src*8})' if m.startswith('vpmovsx') else ''
    setup += f'for(u32 j=0;j<{n//w};++j) r.{out}[j]=(u{8*w}){sign}{v}.{pos}[j]; '
    if i.op0_kind==K.MEMORY:
        return setup+f'(void)xev_move(c,&r,{address(i)},{n},{w},{mask},0,1,0,{lit(i.ip)});'
    return setup+f'xev_commit(&{z(i.op0_register)},&r,{n},{w},{mask},{zero});'


def data_op(i,m,z,mask,zero):
    a,b = i.op0_register,i.op1_register
    n = size(i,0)
    if m in ('vgatherdps','vgatherdpd','vpgatherdd','vpgatherqd','vgatherqps','vgatherqpd'):
        return gather(i,m,z,mask)
    if m in ('vpmovsxdq','vpmovzxdq','vpmovzxbd','vpmovzxwd','vpmovwb','vpmovdw','vpmovsxbd','vpmovsxwd','vpmovdb'):
        return resize(i,m,z,mask,zero)
    if m in ('vpinsrb','vpinsrw'):
        w = 1 if m=='vpinsrb' else 2
        return (f'X64Vector r={z(b)}; r.{m[-1]}[{i.immediate8&(16//w-1)}]=(u{w*8}){read(i,2)}; '
                f'xev_commit(&{z(a)},&r,16,{w},UINT64_MAX,0);')
    if m=='vpextrb':
        return write(i,0,f'{z(b)}.b[{i.immediate8&15}]')
    if m=='vmovq':
        value = z(b)+'.q[0]' if Reg.is_xmm(b) else read(i,1)
        if not Reg.is_xmm(a):
            return write(i,0,value)
        return f'u64 v={value}; memset(&{z(a)},0,64); {z(a)}.q[0]=v;'
    if m=='vmovlhps':
        return (f'X64Vector r={z(b)}; r.q[1]={z(i.op2_register)}.q[0]; '
                f'xev_commit(&{z(a)},&r,16,8,UINT64_MAX,0);')
    if m=='vpmovm2b':
        return (f'for(u32 j=0;j<{n};++j) {z(a)}.b[j]=(u8)(0u-((c->k[{Reg.number(b)}]>>j)&1)); '
                + (f'memset({z(a)}.b+{n},0,{64-n});' if n<64 else ''))
    if m in ('vextractps','vpextrd','vpextrq'):
        field,top = ('q',1) if m=='vpextrq' else ('d',3)
        return write(i,0,f'{z(b)}.{field}[{i.immediate8&top}]')
    if m=='vextractf32x4' or (m=='vextracti32x4' and i.op0_kind==K.MEMORY):
        offset = (i.immediate8 & (size(i,1)//16-1))*16
        if i.op0_kind==K.REGISTER:
            return (f'X64Vector r={{0}}; memcpy(&r,{z(b)}.b+{offset},16); '
                    f'xev_commit(&{z(a)},&r,16,4,{mask},{zero});')
        return (f'X64Vector r={{0}}; memcpy(&r,{z(b)}.b+{offset},16); '
                f'(void)xev_move(c,&r,{address(i)},16,4,{mask},0,1,0,{lit(i.ip)});')
    if m in ('vpbroadcastb','vpbroadcastw'):
        w = 1 if m.endswith('b') else 2
        field = m[-1]
        value = f'{z(b)}.{field}[0]' if Reg.is_xmm(b) else read(i,1)
        guard = f'if({mask}&{lit((1<<(n//w))-1)})' if i.has_op_mask else ''
        return (f'X64Vector r={{0}}; {guard} {{ '
                f'u{8*w} v=(u{8*w}){value}; for(u32 j=0;j<{n//w};++j) r.{field}[j]=v; }} '
                f'xev_commit(&{z(a)},&r,{n},{w},{mask},{zero});')
    if m in ('vbroadcasti32x4','vbroadcastf32x4'):
        guard = f'if({mask}&{lit((1<<(n//4))-1)})' if i.has_op_mask else ''
        return (f'X64Vector r={{0}}; {guard} {{ '
                f'memcpy(&r,c->map(c,{address(i)},16,0),16); '
                f'for(u32 j=16;j<{n};j+=16) memcpy(r.b+j,&r,16); }} '
                f'xev_commit(&{z(a)},&r,{n},4,{mask},{zero});')
