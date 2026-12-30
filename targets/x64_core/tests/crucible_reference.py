"""Independent byte-string reference for the Top-10 AVX-512 samples."""
from math import copysign, frexp, isnan, sqrt
from random import Random
from struct import pack, unpack

from x64.decode import K, Reg, R, name, number, size
from evex_reference import words, join
from fused64 import fused

BASE = 1<<32
FULL = (1<<64)-1
SPECIAL = ('vrcp14ps','vrcp28ss','vrcp28sd','vrsqrt28sd','vgetmantsd')
DOUBLE = ('vmovsd','vmovhpd','vbroadcastsd','vxorpd','vmulpd','vsubpd','vpminuq',
          'vpermilpd','vrcp28sd','vrsqrt28sd','vgetmantsd')
SCALAR = ('vmulss','vcmpss','vmovsd','vmovss','vrcp28ss','vrcp28sd','vrsqrt28sd','vgetmantsd')


def real(x,w):
    return unpack('<f' if w==4 else '<d',x.to_bytes(w,'little'))[0]


def bits(x,w):
    return int.from_bytes(pack('<f' if w==4 else '<d',x),'little')


def special(m,x,w,imm):
    value = real(x,w)
    inf = bits(float('inf'),w)
    quiet = 1<<(22 if w==4 else 51)
    negative = copysign(1,value)<0
    if isnan(value):
        return x|quiet
    if m=='vgetmantsd':
        sign = -1 if negative and not imm&4 else 1
        if not value:
            return bits(sign,w)
        if negative and imm&8:
            return bits(-float('inf'),w)|quiet
        if abs(value)==float('inf'):
            return bits(sign,w)
        f,e = frexp(abs(value))
        result = [2*f,2*f if e%2 else f,f,2*f if f<.75 else f][imm&3]
        return bits(sign*result,w)
    flush = m!='vrcp14ps'
    threshold = 2.0**(-126 if w==4 else -1022)
    if not value or (flush and abs(value)<threshold):
        return bits(copysign(float('inf'),value),w)
    if m=='vrsqrt28sd':
        if negative:
            return bits(-float('inf'),w)|quiet
        return bits(1/sqrt(value),w)
    result = 1/value
    if flush and abs(result)<threshold:
        result = copysign(0,result)
    try:
        return bits(result,w)
    except OverflowError:
        return inf | (int(negative)<<(8*w-1))


def predicate(m,a,b,imm):
    if m=='vptestmb':
        return bool(a&b)
    if m.startswith('vpcmp'):
        x,y = (v-(1<<32) if v>=1<<31 else v for v in (a,b))
        return (x==y,x<y,x<=y,False,x!=y,x>=y,x>y,True)[6 if m=='vpcmpgtd' else imm&7]
    x,y = real(a,4),real(b,4)
    unordered = isnan(x) or isnan(y)
    return (x==y,x<y,x<=y,unordered,x!=y,not x<y,not x<=y,not unordered,
            unordered or x==y,not x>=y,not x>y,False,not unordered and x!=y,x>=y,x>y,True)[imm&15]


def vector_result(m,src,other,dst,w,count,imm,mem):
    left,right,old = (words(x,w) for x in (src,other,dst))
    if m in ('vmovss','vmovsd','vmovaps','vmovntdq'):
        return other
    if m=='vmovhpd':
        return src[8:16] if mem else src[:8]+other[:8]
    if m=='vbroadcastsd':
        return other[:8]*count
    if m=='vinsertf32x4':
        at = (imm%(count//4))*16
        return src[:at]+other[:16]+src[at+16:]
    if m=='vinsertps':
        left[imm//16%4] = right[0 if mem else imm//64]
        return join(0 if imm&(1<<j) else left[j] for j in range(4))
    if m.startswith('vpermt2'):
        table = old[:count]+right[:count]
        return join(table[j%len(table)] for j in left[:count])
    if m.startswith('vpermil'):
        stride = 16//w
        if imm is not None:
            choice = [(imm//(stride**(j%4 if w==4 else j)))%stride for j in range(count)]
        else:
            choice = [(v if w==4 else v//2)%stride for v in right[:count]]
        return join((left[j//stride*stride+v] for j,v in enumerate(choice)),w)
    if m=='vpsllw':
        shift = imm if imm is not None else words(other,8)[0]
        return join((v<<min(16,shift) for v in left),2)

    def lane(x,y,a):
        if m in SPECIAL:
            return special(m,y,w,imm)
        if m in ('vxorps','vxorpd'):
            return x^y
        if m=='vandps':
            return x&y
        if m=='vpminuq':
            return min(x,y)
        if m=='vpmulld':
            return x*y
        if m=='vfmadd213ps':
            return fused(x,a,y,32)
        if m=='vfmsub231ps':
            return fused(x,y,a,32,subtract=True)
        l,r = real(x,w),real(y,w)
        if m=='vdivps':
            return bits(l/r,w)
        if m=='vsubpd':
            return bits(l-r,w)
        assert m in ('vmulpd','vmulss')
        return bits(l*r,w)
    return join((lane(x,y,a) for x,y,a in zip(left,right,old)),w)


def sample(i,seed):
    m = name(i)
    rng = Random(seed+100*i.code)
    r = [rng.getrandbits(64) for _ in range(16)]
    k = [rng.getrandbits(64) for _ in range(8)]
    if seed%8 < 4:
        k = [[0,FULL,1,1<<63][seed%8]]*8
    z = [rng.randbytes(64) for _ in range(32)]
    mem = rng.randbytes(64)
    store = i.op0_kind==K.MEMORY
    w = 8 if m in DOUBLE else 2 if m=='vpsllw' else 1 if m=='vptestmb' else 4
    if i.memory_base:
        r[number(i.memory_base)] = BASE-i.memory_displacement
    if m=='vscatterdps':
        r[2] += 32
        z[3] = join(rng.randrange(-8,8)*4//i.memory_index_scale for _ in range(16))
    if m in SPECIAL or m in ('vcmpps','vcmpss'):
        if i.has_op_mask and seed%2:
            k[Reg.number(i.op_mask)] |= 1
        inf = bits(float('inf'),w)
        vals = [0,1,inf,inf+17,inf-1,bits(1.5,w),bits(3.25,w),bits(.75,w),
                bits(1,w),bits(2,w),bits(1.499,w),bits(float('nan'),w),bits(.25,w)]
        vals += [v|(1<<(8*w-1)) for v in vals]
        z[2] = mem = join((vals[(seed//2+j)%len(vals)] for j in range(64//w)),w)
    if m in ('vmulpd','vmulss','vsubpd','vdivps','vfmadd213ps','vfmsub231ps'):
        for j in (1,2,16,17):
            z[j] = join((bits((rng.randrange(1,1<<23)/32768)*rng.choice((-1,1)),w)
                         for _ in range(64//w)),w)
        mem = z[2]
    if m=='vpsllw' and i.op2_kind!=K.IMMEDIATE8:
        z[2] = mem = join([[0,1,7,15,16,17,1<<32,FULL][seed%8]],8)+mem[8:]

    def snapshot():
        return join(r+k,8)+b''.join(z)+mem+pack('<I',0xad7)

    def operand(j):
        reg = i.op_register(j)
        if i.op_kind(j)==K.MEMORY:
            return mem
        if Reg.is_vector_register(reg):
            return z[number(reg)]
        if Reg.is_k(reg):
            return join([k[Reg.number(reg)]],8)
        return join([r[number(reg)]],8)

    initial = snapshot()
    mask = k[Reg.number(i.op_mask)] if i.has_op_mask else FULL
    a = i.op0_register
    dst = Reg.number(a) if a else None
    if m=='mov':
        val = {R.CS:51,R.SS:43,R.DS:43,R.ES:43,R.FS:83,R.GS:43}[i.op1_register]
        if store:
            mem = pack('<H',val)+mem[2:]
        else:
            r[number(a)] = val | (r[number(a)]&~65535 if size(i,0)==2 else 0)
    elif m.startswith('kmov'):
        n = 1 if m=='kmovb' else 2
        src = operand(1)[:n]
        if store:
            mem = src+mem[n:]
        else:
            (k if Reg.is_k(a) else r)[dst] = int.from_bytes(src,'little')
    elif m=='vscatterdps':
        for j,index in enumerate(words(z[3],4,True)[:size(i,1)//4]):
            if mask&(1<<j):
                at = 32+index*i.memory_index_scale
                mem = mem[:at]+z[0][4*j:4*j+4]+mem[at+4:]
        k[Reg.number(i.op_mask)] = 0
    else:
        imm = i.immediate8 if i.op_kind(i.op_count-1)==K.IMMEDIATE8 else None
        last = i.op_count-1-int(imm is not None)
        src,other = operand(1),operand(last)
        if i.is_broadcast:
            other = other[:w]*(64//w)
            if last==1:
                src = other
        n = w if m in SCALAR else size(i,int(Reg.is_k(a)))
        if Reg.is_k(a):
            pred = [predicate(m,x,y,imm) for x,y in zip(words(src[:n],w),words(other[:n],w))]
            k[dst] = sum(int(v)<<j for j,v in enumerate(pred))&mask
        else:
            old = mem if store else z[dst]
            memory_insert = m=='vinsertps' and i.op_kind(last)==K.MEMORY
            computed = vector_result(m,src,other,old,w,n//w,imm,store or memory_insert)
            assert len(computed)>=n
            result = b''.join(computed[j:j+w] if mask&(1<<(j//w)) else
                              bytes(w) if i.zeroing_masking else old[j:j+w] for j in range(0,n,w))
            if store:
                mem = result+mem[n:]
            else:
                if m in SCALAR and last==2:
                    result += src[n:16]
                z[dst] = result.ljust(64,b'\0')
    return initial+snapshot()
