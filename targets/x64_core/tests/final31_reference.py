"""Full-state AVX-512 reference. Work on byte strings and exact rational values."""
from fractions import Fraction
from math import ceil, copysign, floor, inf, isfinite, isnan, nextafter, sqrt, trunc
from random import Random
from struct import pack

from x64.decode import K, Reg, name, number, size
from crucible_reference import real, bits
from evex_reference import join, words
from full31_reference import signed
from fused64 import convert, fused
from test_mask_edges import sample as mask_sample

ALL = 2**64-1
SCALAR = set('vaddsd vsubsd vdivsd vsqrtsd vminsd vcmpsd vrndscalesd vcvtss2sd vcvtsd2ss '
             'vfmadd213sd vfmadd231sd vfmadd132ss vfmsub213ss'.split())


def integer(x,width,mode=3):
    limit = 1<<(width-1)
    if isfinite(x):
        n = (round,floor,ceil,trunc)[mode](x)
        if -limit<=n<limit:
            return n
    return -limit


def arithmetic(m,a,b,mode):
    # The test generator uses finite nonzero inputs here. Compare with the
    # exact value to adjust Python's nearest result for directed rounding.
    x,y = Fraction(a),Fraction(b)
    q = x+y if m=='vaddsd' else x-y if m=='vsubsd' else x/y
    if not q:
        return bits(-0. if mode==1 else 0.,8)
    v = float(q)
    if mode==3:
        mode = 1 if q>0 else 2
    if mode==1 and v>q:
        v = nextafter(v,-inf)
    if mode==2 and v<q:
        v = nextafter(v,inf)
    return bits(v,8)


def lane(i,m,w,d,x,y):
    imm = i.immediate8
    mode = max(i.rounding_control-1,0)
    if m.startswith(('vfm','vfn')):
        args = [(d,x,y)[int(ch)-1] for ch in m[-5:-2]]
        return fused(*args,w*8,m.startswith('vfn'),'sub' in m,0x1f80+(mode<<13))
    if m=='vpmovd2m':
        return y>=2**31
    if m=='vptestnmb':
        return not x&y
    if m=='vpmaxsd':
        return max(signed(x,4),signed(y,4))
    if m=='vplzcntd':
        return 32-y.bit_length()
    if m=='vandnpd':
        return ~x&y
    if m=='vorpd':
        return x|y
    if m in ('vpblendmq','vblendmpd'):
        return y
    if m=='vcvtps2dq':
        return integer(real(y,4),32,mode)
    a,b = real(x,8),real(y,8)
    if m in ('vaddsd','vdivsd','vsubsd'):
        return arithmetic(m,a,b,mode)
    if m in ('vmaxpd','vminpd','vminsd'):
        return x if (a>b if m=='vmaxpd' else a<b) else y
    if m=='vcmpsd':
        nan = isnan(a) or isnan(b)
        return (a==b,a<b,a<=b,nan,a!=b,not a<b,not a<=b,not nan,
                nan or a==b,not a>=b,not a>b,False,not nan and a!=b,a>=b,a>b,True)[imm%16]
    if m=='vfpclasspd':
        quiet = bool(y&2**51)
        classes = [isnan(b) and quiet,y==0,y==2**63,b==inf,b==-inf,
                   0<abs(b)<2.**-1022,-inf<b<0,isnan(b) and not quiet]
        return any(match and imm>>j&1 for j,match in enumerate(classes))
    if isnan(b):
        return y|2**51
    if m.startswith('vrndscale'):
        scale = 2**(imm//16)
        if not isfinite(b) or abs(b)>=2**52:
            return y
        rounded = (round,floor,ceil,trunc)[0 if imm&4 else imm%4](b*scale)
        return bits(copysign(abs(rounded)/scale,b),8)
    assert m in ('vsqrtpd','vsqrtsd','vrsqrt14pd')
    if b<0:
        return 0xfff8000000000000
    v = sqrt(b)
    if m=='vrsqrt14pd':
        return bits(1/v if v else copysign(inf,v),8)
    if mode and isfinite(v):
        square = Fraction(v)**2
        if mode==2 and square<b:
            v = nextafter(v,inf)
        if mode!=2 and square>b:
            v = nextafter(v,-inf)
    return bits(v,8)


def sample(i,seed):
    m = name(i)
    if m.startswith('k'):
        return mask_sample(i,seed)
    rng = Random(i.code*1000+seed)
    r = [rng.getrandbits(64) for _ in range(16)]
    k = [(0,ALL,1,0xaaaa)[seed] if seed<4 else rng.getrandbits(64) for _ in range(8)]
    mask = k[number(i.op_mask)] if i.has_op_mask else ALL
    z = [rng.randbytes(64) for _ in range(32)]
    data = rng.randbytes(64)
    dst = number(i.op0_register)
    store = i.op0_kind==K.MEMORY
    compare = Reg.is_k(i.op0_register)
    w = (1 if m=='vptestnmb' else 2 if m=='vcvtps2ph' else
         8 if m.endswith(('sd','pd')) and m!='vpmaxsd' or m=='vpblendmq' else 4)
    imm = i.immediate8
    if i.memory_base and not i.is_ip_rel_memory_operand:
        r[number(i.memory_base)] = (2**32-i.memory_displacement)&ALL
    if Reg.is_gpr(i.memory_index):
        r[number(i.memory_index)] = 0
    if m=='vscatterdpd':
        r[number(i.memory_base)] += 32
        z[number(i.memory_index)] = join(rng.sample(range(-4,4),8)).ljust(64,b'\0')
    if m=='vpslld' and i.op2_kind!=K.IMMEDIATE8:
        shift = join([(0,1,31,32,33,2**32,ALL)[seed%7]],8)
        if i.op2_kind==K.MEMORY:
            data = shift+data[8:]
        else:
            pos = number(i.op2_register)
            z[pos] = shift+z[pos][8:]
    if m.startswith(('vfm','vfn','vmin','vmax','vsqrt','vrsqrt','vcmp','vrnd','vfpclass',
                     'vadd','vsub','vdiv')):
        def values():
            edge = [bits(v,w) for v in (0.,-0.,1.,-1.,inf,-inf,0.5,1.5,2.5)]
            edge += [1,1+(1<<(8*w-1)),bits(inf,w)+9,bits(float('nan'),w)+3]
            if m in ('vaddsd','vdivsd','vsubsd'):
                return join([bits((rng.randint(-5000,5000) or 1)/127,w) for _ in range(64//w)],w)
            if seed<10:
                return join([rng.choice(edge) for _ in range(64//w)],w)
            return rng.randbytes(64)
        for j in range(i.op_count):
            if Reg.is_vector_register(i.op_register(j)):
                z[number(i.op_register(j))] = values()
        data = values()

    def source(j):
        if i.op_kind(j)==K.MEMORY:
            return data
        a = i.op_register(j)
        if Reg.is_gpr(a):
            return join([r[number(a)]],8)
        return z[number(a)]

    def snapshot():
        return join(r+k,8)+b''.join(z)+data+pack('<I',0xad7)

    initial = snapshot()
    old,left = source(0),source(1)
    last = i.op_count-1-int(i.op_kind(i.op_count-1)==K.IMMEDIATE8)
    right = source(last)
    n = w if m in SCALAR else size(i,int(compare))
    if m=='vscatterdpd':
        for j,idx in enumerate(words(z[number(i.memory_index)],4,True)[:size(i,1)//8]):
            if mask>>j&1:
                at = 32+idx*i.memory_index_scale
                data = data[:at]+left[j*8:j*8+8]+data[at+8:]
        k[number(i.op_mask)] = 0
    elif m=='vmovlpd':
        if store:
            data = left[:8]+data[8:]
        else:
            z[dst] = right[:8]+left[8:16]+bytes(48)
    elif m=='vpextrb':
        v = left[imm%16]
        if store:
            data = bytes([v])+data[1:]
        else:
            r[dst] = v
    elif m in ('vpinsrb','vpinsrw'):
        unit = 1 if m.endswith('b') else 2
        at = (imm*unit)%16
        z[dst] = left[:at]+right[:unit]+left[at+unit:16]+bytes(48)
    elif m=='vcvttss2si':
        r[dst] = integer(real(words(left)[0],4),8*n)%(256**n)
    else:
        if m=='vfpclasspd' and i.is_broadcast:
            n = 16<<i.op_code().l
        if m in ('vcvtps2ph','vcvttpd2dq'):
            n = (8<<i.op_code().l) if i.is_broadcast else size(i,1)//2
        src = {'vcvtdq2pd':4,'vcvttpd2dq':8,'vcvtph2ps':2,'vcvtps2ph':4,
               'vcvtss2sd':4,'vcvtsd2ss':8,'vpmovsxwd':2}.get(m,w)
        ys = words(right,src)
        if i.is_broadcast:
            ys = ys[:1]*(n//w)
        if m=='vpmovsxwd':
            out = words(right,2,True)
        elif m=='vcvtdq2pd':
            out = [bits(signed(v,4),8) for v in ys]
        elif m=='vcvttpd2dq':
            out = [integer(real(v,8),32) for v in ys]
        elif src!=w:
            mode = imm%4 if m=='vcvtps2ph' and not imm&4 else max(0,i.rounding_control-1)
            out = [convert(v,src*8,w*8,mode) for v in ys]
        elif m=='vpslld':
            amount = imm if last==1 else words(right,8)[0]
            out = [v<<min(amount,32) for v in (ys if last==1 else words(left))]
        else:
            out = [lane(i,m,w,*args) for args in zip(words(old,w),words(left,w),ys)]
        if compare:
            k[dst] = sum(int(v)<<j for j,v in enumerate(out[:n//w]))&mask
        else:
            merge = bytes(64) if i.zeroing_masking else left if 'blend' in m else old
            new = join((out[j] if mask>>j&1 else prev for j,prev in enumerate(words(merge[:n],w))),w)
            if store:
                data = new+data[n:]
            else:
                if m in SCALAR:
                    new += (old if m.startswith(('vfn','vfm')) else left)[w:16]
                z[dst] = new.ljust(64,b'\0')
    return initial+snapshot()
