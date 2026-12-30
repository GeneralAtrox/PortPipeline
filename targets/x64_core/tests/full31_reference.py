"""Independent little-endian SDM model for the Full31 instruction records."""
from math import ceil, floor, trunc, sqrt, frexp, isnan, copysign, isinf
from random import Random
from struct import pack

from x64.decode import name, Reg, K, size, number
from evex_reference import words, join
from crucible_reference import real, bits
from fused64 import fused

BASE = 1<<32
ALL = (1<<64)-1
FLOAT = set('vsqrtps vfnmsub213ps vsubss vaddpd vmaxps vfmadd231pd vfmadd132ps vdivpd '
            'vfmsub213ps vfnmadd213ps vrndscaleps vucomisd vucomiss vaddss vdivss '
            'vrsqrt14ps vfnmadd231ps vfmadd132pd vcvttps2dq vgetexpsd'.split())


def signed(x,w):
    top = 1<<(w*8-1)
    return (x^top)-top


def floating(m,d,a,b,w,imm):
    if m.startswith(('vfm','vfn')):
        args = [(d,a,b)[int(k)-1] for k in m[-5:-2]]
        return fused(*args,8*w,m.startswith('vfn'),'sub' in m)
    x,y = real(a,w),real(b,w)
    if m=='vmaxps':
        return a if x>y else b
    if isnan(y):
        return b|(1<<(22 if w==4 else 51))
    if m=='vcvttps2dq':
        return trunc(y) if -(1<<31)<=y<1<<31 else 1<<31
    if m=='vgetexpsd':
        return bits(float('inf') if isinf(y) else frexp(y)[1]-1 if y else -float('inf'),8)
    if m in ('vsqrtps','vrsqrt14ps'):
        if y<0:
            return 0xffc00000
        v = sqrt(y)
        if m=='vrsqrt14ps':
            v = 1/v if v else copysign(float('inf'),v)
    elif m=='vrndscaleps':
        if isinf(y):
            return b
        scale = 1<<(imm>>4)
        v = (round,floor,ceil,trunc)[0 if imm&4 else imm&3](y*scale)/scale
        v = copysign(v,y)
    elif m.startswith('vdiv'):
        if not y:
            if not x:
                return 0xffc00000 if w==4 else 0xfff8000000000000
            return bits(copysign(float('inf'),x*y),w)
        v = x/y
    else:
        v = x-y if m=='vsubss' else x+y
    return bits(v,w)


def calculate(i,m,w,n,d,a,b,imm):
    count = n//w
    if 'unpck' in m:
        out = []
        block = 16//w
        for off in range(0,count,block):
            start = off+('unpckh' in m)*(block//2)
            for j in range(start,start+block//2):
                out.extend((a[j],b[j]))
        return out
    if m in ('vshuff64x2','vshufi64x2'):
        out = []
        for values in (a,b):
            for _ in range(count//4):
                off = (imm%(count//2))*2
                out.extend(values[off:off+2])
                imm //= count//2
        return out
    if m in ('vshufps','vshufpd'):
        out = []
        block = 16//w
        for off in range(0,count,block):
            if w==4:
                sel = imm
            else:
                sel = imm>>off
            for values in (a,b):
                for _ in range(block//2):
                    out.append(values[off+sel%block])
                    sel //= block
        return out
    if m=='vpermi2ps':
        return [(a[:count]+b[:count])[k%(2*count)] for k in d[:count]]
    if m=='vpermpd':
        if i.op2_kind!=K.IMMEDIATE8:
            return [b[k%count] for k in a[:count]]
        return [b[off+(imm>>(2*j))%4] for off in range(0,count,4) for j in range(4)]
    if m=='vmovshdup':
        return [b[j] for j in range(1,count,2) for _ in range(2)]
    if m=='vmovlhps':
        return [a[0],b[0]]
    if m=='vextracti32x4':
        start = 4*(imm%(size(i,1)//16))
        return b[start:start+4]
    if m.startswith('vpbroadcast'):
        return [b[0]]*count
    if m.startswith('vbroadcast'):
        return b[:4]*(n//16)
    if m=='vpdpbusd':
        aa,bb = join(a),join(b)
        return [d[j]+sum(aa[t]*signed(bb[t],1) for t in range(j*4,j*4+4)) for j in range(count)]
    if m=='vpsrld':
        shift = imm if i.op2_kind==K.IMMEDIATE8 else b[0]+(b[1]<<32)
        return [x>>min(shift,32) for x in a[:count]]
    if m=='vcvtsi2ss':
        v = int.from_bytes(join(b)[:size(i,2)],'little',signed=True)
        return [bits(float(v),4)]

    def lane(old,x,y):
        if m in FLOAT:
            return floating(m,old,x,y,w,imm)
        if m in ('vpmovb2m','vpmovw2m'):
            return signed(y,w)<0
        if m.startswith('vpcmp'):
            if m=='vpcmpb':
                x,y = signed(x,1),signed(y,1)
            return [x==y,x<y,x<=y,False,x!=y,x>=y,x>y,True][imm%8]
        if m=='vptestmd':
            return bool(x&y)
        if m in ('vprold','vprord'):
            k = (imm if m=='vprold' else -imm)%32
            return (y<<k)+(y>>(32-k))
        if m in ('vpminsd','vpminsq'):
            return min(signed(x,w),signed(y,w))
        if m=='vpsllvd':
            return x<<min(y,32)
        if m=='vpmuludq':
            return (x%2**32)*(y%2**32)
        if m in ('vpandd','vandpd'):
            return x&y
        if m in ('vorps','vpord'):
            return x|y
        if m.startswith('vmov') or m=='vblendmps':
            return y
        raise AssertionError(m)

    return [lane(*args) for args in zip(d[:count],a,b)]


def sample(i,seed):
    rng = Random(i.code*100+seed)
    m = name(i)
    r = [rng.getrandbits(64) for _ in range(16)]
    k = [rng.getrandbits(64) if seed>3 else (0,ALL,1,0xaaaa)[seed] for _ in range(8)]
    z = [rng.randbytes(64) for _ in range(32)]
    data = rng.randbytes(64)
    flags = 0xad7
    mask = k[Reg.number(i.op_mask)] if i.has_op_mask else ALL
    w = (1 if m in ('vpcmpub','vpcmpb','vpmovb2m','vpbroadcastb','vpmovwb') else
         2 if m in ('vpmovw2m','vpbroadcastw','vpmovdw') else
         8 if m.endswith(('pd','x2','dq','sq')) and m not in ('vpunpckldq','vcvttps2dq')
         or m in ('vgetexpsd','vucomisd','vmovlhps','vmovq') else 4)
    if i.memory_base and not i.is_ip_rel_memory_operand:
        r[number(i.memory_base)] = (BASE-i.memory_displacement)&ALL
    if i.memory_index:
        if Reg.is_gpr(i.memory_index):
            r[number(i.memory_index)] = 0
        else:
            iw = 8 if m=='vpgatherqd' else 4
            r[number(i.memory_base)] += 32
            z[number(i.memory_index)] = join((rng.randrange(-4,4) for _ in range(64//iw)),iw)
    a = i.op0_register
    dst = Reg.number(a)
    scalar = m in ('vaddss','vsubss','vdivss','vcvtsi2ss','vgetexpsd')
    if m in FLOAT:
        def values():
            if seed<6 and m in ('vgetexpsd','vsqrtps','vrsqrt14ps','vmaxps','vrndscaleps',
                                'vucomiss','vucomisd') or seed<4 and m.startswith(('vfm','vfn')):
                edge = [bits(v,w) for v in (0.,-0.,float('inf'),-float('inf'),-1.,1.)]
                edge += [bits(float('inf'),w)+32,1,bits(float('nan'),w)+9]
                return join([rng.choice(edge) for _ in range(64//w)],w)
            return join([bits(rng.randint(-512,512)/8,w) for _ in range(64//w)],w)
        for j in range(i.op_count):
            if Reg.is_vector_register(i.op_register(j)):
                z[number(i.op_register(j))] = values()
        data = values()
    if m in ('vpsrld','vpsllvd') and seed<8:
        v = join([seed*6,0]*8)
        if i.op2_kind==K.MEMORY:
            data = v
        elif i.op2_kind==K.REGISTER:
            z[number(i.op2_register)] = v

    def snapshot():
        return join(r+k,8)+b''.join(z)+data+pack('<I',flags)

    def get(j):
        reg = i.op_register(j)
        if i.op_kind(j)==K.MEMORY:
            return data
        if Reg.is_vector_register(reg):
            return z[Reg.number(reg)]
        if Reg.is_k(reg):
            return join([k[Reg.number(reg)]],8)
        return join([r[number(reg)]],8)

    initial = snapshot()
    if m=='ffree':
        return initial*2  # Physical stack tags checked separately by the C probe.
    if m.startswith('k'):
        b = k[Reg.number(i.op1_register)]
        top = (1<<(8<<'bwdq'.index(m[-1])))-1
        if 'test' in m:
            x = k[dst]
            if 'or' in m:
                zero,carry = not ((x|b)&top), ((x|b)&top)==top
            else:
                zero,carry = not (x&b&top), not (~x&b&top)
            flags = (flags&~0x8d5) | (zero<<6) | carry
        else:
            k[dst] = (~b if m=='knotb' else b^k[Reg.number(i.op2_register)])&top
        return initial+snapshot()
    last = i.op_count-1-int(i.op_kind(i.op_count-1)==K.IMMEDIATE8)
    left,right = get(1),get(last)
    old = get(0).ljust(64,b'\0')
    if m.startswith('vucomi'):
        x,y = [real(words(v,w)[0],w) for v in (old,right)]
        flags = (flags&~0x8d5)|(69 if isnan(x) or isnan(y) else 64 if x==y else int(x<y))
        return initial+snapshot()
    n = w if scalar or m in ('vmovq','vextractps') else size(i,int(Reg.is_k(a)))
    if m in ('vpmovwb','vpmovdw'):
        n = size(i,1)//2
    if 'gather' in m:
        iw = 8 if m=='vpgatherqd' else 4
        n = min(n,Reg.size(i.memory_index)//iw*w)
        indexes = words(z[number(i.memory_index)],iw,True)
        offsets = [32+t*i.memory_index_scale for t in indexes]
        out = [int.from_bytes(data[t:t+w],'little') for t in offsets]
        k[Reg.number(i.op_mask)] = 0
    elif m.startswith('vpmov') and not m.endswith('2m'):
        src = 1<<'bwdq'.index(m[-2])
        out = words(right,src,'sx' in m)
    elif m=='vextractps':
        out = [words(right)[i.immediate8%4]]
    else:
        if i.is_broadcast:
            right = right[:w]*(64//w)
        if last==1:
            left = right
        out = calculate(i,m,w,n,words(old,w),words(left,w),words(right,w),i.immediate8)
    if Reg.is_k(a):
        k[dst] = sum(v<<j for j,v in enumerate(out)) & mask
    else:
        merge = bytes(64) if i.zeroing_masking else left if m=='vblendmps' else old
        result = join([out[j] if mask>>j&1 else v for j,v in enumerate(words(merge[:n],w))],w)
        if i.op0_kind==K.MEMORY:
            data = result+data[n:]
        elif Reg.is_gpr(a):
            r[number(a)] = int.from_bytes(result,'little')
        else:
            if scalar:
                result += left[w:16]
            z[dst] = result.ljust(64,b'\0')
    return initial+snapshot()
