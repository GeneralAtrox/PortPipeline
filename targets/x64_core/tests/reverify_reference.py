"""Independent byte-level model for the second uncapped Full31 census."""
from math import sqrt, copysign, isnan
from random import Random
from struct import pack
from x64.decode import K, Reg, name, number, size
from evex_reference import words, join
from crucible_reference import real, bits
from fused64 import convert, fused
from full31_reference import signed

ALL = 2**64-1
BASE = 1<<32


def result(i,m,w,count,d,a,b):
    imm = i.immediate8
    if m=='vshufi32x4':
        out = []
        blocks = count//4
        for v in (a,b):
            for _ in range(blocks//2):
                idx = 4*(imm%blocks)
                out.extend(v[idx:idx+4])
                imm //= blocks
        return out
    if m=='vpermq' and i.op2_kind==K.IMMEDIATE8:
        return [b[base+((imm>>(2*j))%4)] for base in range(0,count,4) for j in range(4)]
    if m=='vpsllq':
        shift = imm if i.op2_kind==K.IMMEDIATE8 else b[0]
        return [x<<min(64,shift) for x in (b if i.op2_kind==K.IMMEDIATE8 else a)]
    if m.startswith('vperm'):
        if 'i2' in m:
            source,index = a[:count]+b[:count],d
        elif 't2' in m:
            source,index = d[:count]+b[:count],a
        else:
            source,index = b[:count],a
        return [source[v%len(source)] for v in index[:count]]
    if 'unpck' in m:
        chunk = 16//w
        start = chunk//2 if 'unpckh' in m else 0
        return [v[j] for off in range(0,count,chunk)
                for j in range(off+start,off+start+chunk//2) for v in (a,b)]
    if m=='vmovddup':
        return [v for v in b[::2] for _ in range(2)]
    if m=='vextractf32x4':
        offset = 4*(imm%(size(i,1)//16))
        return b[offset:offset+4]
    if m.startswith('vpextr'):
        return [b[imm%(16//w)]]
    if m=='vpsrad':
        shift = imm if i.op2_kind==K.IMMEDIATE8 else b[0]+(b[1]<<32)
        return [signed(x,4)>>min(shift,31) for x in (b if i.op2_kind==K.IMMEDIATE8 else a)]
    if m=='vpmovsxbd':
        return words(join(b),1,True)
    if m=='vpmovdb':
        return words(join(b,1))
    if m.startswith('vcvt'):
        return [convert(x,8*(12-w),8*w,max(i.rounding_control-1,0)) for x in words(join(b,w),12-w)]

    def lane(old,x,y):
        if m.startswith(('vfm','vfn')):
            args = [(old,x,y)[int(ch)-1] for ch in m[-5:-2]]
            return fused(*args,8*w,m.startswith('vfn'),'sub' in m,0x1f80|max(0,i.rounding_control-1)<<13)
        if m=='vpaddb':
            return x+y
        if m=='vpsubd':
            return x-y
        if m=='vpandq':
            return x&y
        if m=='vptestnmd':
            return not x&y
        if m=='vpcmpeqd':
            return x==y
        if m in ('vmovdqu16','vpblendmd'):
            return y
        p,q = real(x,w),real(y,w)
        if m=='vcmppd':
            nan = isnan(p) or isnan(q)
            return (p==q,p<q,p<=q,nan,p!=q,not p<q,not p<=q,not nan,
                    nan or p==q,not p>=q,not p>q,False,not nan and p!=q,p>=q,p>q,True)[imm%16]
        if m in ('vminss','vminps','vmaxss'):
            return x if (p>q if m=='vmaxss' else p<q) else y
        if m=='vmulsd':
            # A signed zero of product sign leaves the exact product unchanged.
            return fused(x,y,(x^y)&(1<<63),64,mxcsr=0x1f80|max(0,i.rounding_control-1)<<13)
        if isnan(q):
            return y|(1<<(22 if w==4 else 51))
        if 'sqrt' in m:
            if q<0:
                return 0xffc00000
            q = sqrt(q)
            if m=='vsqrtss':
                nearest = bits(q,w)
                square = real(nearest,w)**2
                if i.rounding_control==3 and square<real(y,w):
                    return nearest+1
                if i.rounding_control in (2,4) and square>real(y,w):
                    return nearest-1
                return nearest
        assert '14' in m
        return bits(1/q if q else copysign(float('inf'),q),w)

    return [lane(*triple) for triple in zip(d,a,b)]


def sample(i,seed):
    m = name(i)
    rng = Random(seed+i.code*100)
    r = [rng.getrandbits(64) for _ in range(16)]
    k = [(0,ALL,1,0xaaaa)[seed] if seed<4 else rng.getrandbits(64) for _ in range(8)]
    z = [rng.randbytes(64) for _ in range(32)]
    data = rng.randbytes(64)
    dst = Reg.number(i.op0_register)
    mask = k[Reg.number(i.op_mask)] if i.has_op_mask else ALL
    scalar = m.endswith(('ss','sd'))
    w = (1 if m in ('vpaddb','vpmovm2b','vpmovdb') else 2 if m=='vmovdqu16' else
         8 if m.endswith(('pd','sd','qdq')) or m in ('vpextrq','vpandq','vmovddup','vpermq','vpsllq') else 4)
    if i.memory_base and not i.is_ip_rel_memory_operand:
        r[number(i.memory_base)] = (BASE-i.memory_displacement)&ALL
    if i.memory_index:
        if Reg.is_gpr(i.memory_index):
            r[number(i.memory_index)] = 0
        else:
            r[number(i.memory_base)] += 32
            z[number(i.memory_index)] = join([rng.randrange(-4,4) for _ in range(8)],8)
    if m.startswith(('vfm','vfn','vmin','vmax','vrcp','vrsqrt','vsqrt','vmul','vcmp')):
        def values():
            edges = [bits(v,w) for v in (-0.,0.,1.,-1.,float('inf'),-float('inf'))]
            edges += [1,bits(float('nan'),w)+7,bits(float('inf'),w)+19]
            return join([rng.choice(edges) if seed<8 else bits(rng.randint(-8191,8191)/128,w)
                         for _ in range(64//w)],w)
        for j in range(i.op_count):
            if Reg.is_vector_register(i.op_register(j)):
                z[number(i.op_register(j))] = values()
        data = values()
    if m in ('vpsrad','vpsllq') and i.op2_kind!=K.IMMEDIATE8 and seed<10:
        shift = join([seed*4]+[0]*7,8)
        if i.op2_kind==K.MEMORY:
            data = shift
        else:
            z[number(i.op2_register)] = shift

    def get(j):
        if i.op_kind(j)==K.MEMORY:
            return data
        v = i.op_register(j)
        return z[number(v)] if Reg.is_vector_register(v) else bytes(64)

    def snapshot():
        return join(r+k,8)+b''.join(z)+data+pack('<I',0xad7)

    initial = snapshot()
    if m.startswith('k'):
        a = k[Reg.number(i.op1_register)]
        b = k[Reg.number(i.op2_register)]
        k[dst] = {'kandb':a&b,'korb':a|b,'kxorb':a^b,'kshiftlb':a<<i.immediate8,
                  'knotw':~a}[m]%(65536 if m=='knotw' else 256)
        return initial+snapshot()
    cmp = Reg.is_k(i.op0_register)
    n = w if scalar else size(i,int(cmp))
    last = i.op_count-1-int(i.op_kind(i.op_count-1)==K.IMMEDIATE8)
    old,left,right = get(0),get(1),get(last)
    if i.is_broadcast:
        unit = 12-w if m.startswith('vcvt') else w
        right = right[:unit]*(64//unit)
    if m=='vcvtpd2ps':
        n = (2,4,8)[i.op_code().l]*4
    if m=='vpmovdb':
        n = size(i,1)//4
    if m=='vpmovm2b':
        v = k[Reg.number(i.op1_register)]
        out = [-((v>>j)&1) for j in range(n)]
    elif 'gather' in m:
        n = Reg.size(i.memory_index)//8*w
        offsets = [32+t*i.memory_index_scale for t in words(z[number(i.memory_index)],8,True)]
        out = [int.from_bytes(data[t:t+w],'little') for t in offsets]
        k[Reg.number(i.op_mask)] = 0
    else:
        out = result(i,m,w,n//w,words(old,w),words(left,w),words(right,w))
    if cmp:
        k[dst] = sum(int(v)<<j for j,v in enumerate(out[:n//w]))&mask
    else:
        merge = bytes(64) if i.zeroing_masking else left if m=='vpblendmd' else old
        new = join([out[j] if mask>>j&1 else v for j,v in enumerate(words(merge[:n],w))],w)
        if i.op0_kind==K.MEMORY:
            data = new+data[n:]
        elif Reg.is_gpr(i.op0_register):
            r[number(i.op0_register)] = int.from_bytes(new,'little')
        else:
            if scalar:
                new += (old if m.startswith(('vfm','vfn')) else left)[w:16]
            z[dst] = new.ljust(64,b'\0')
    return initial+snapshot()
