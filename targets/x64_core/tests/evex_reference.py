"""Little-endian byte strings and mathematical integers for the SIMD judge."""
from struct import pack, unpack

U32 = 2**32-1


def words(s, n=4, signed=False):
    return [int.from_bytes(s[j:j+n], 'little', signed=signed) for j in range(0, len(s), n)]


def join(seq, n=4):
    return b''.join((v % (256**n)).to_bytes(n, 'little') for v in seq)


def rr(v, n):
    return ((v >> n) | (v << (32-n))) & U32


def sha(m, x, y, msg, sel):
    a, b = words(x[:16]), words(y[:16])
    if m=='sha1rnds4':
        A, B, C, D = reversed(a)
        E = 0  # E0 is pre-added to W0
        for w in reversed(b):
            f = [(B&C) ^ (~B&D), B^C^D, (B&C) ^ (C&D) ^ (B&D), B^C^D][sel]
            k = [1518500249, 1859775393, 2400959708, 3395469782][sel]
            A,B,C,D,E = (rr(A,27)+f+E+k+w)&U32,A,rr(B,2),C,D
        return join([D,C,B,A])
    if m=='sha1nexte':
        return join(b[:3]+[b[3]+rr(a[3],2)])
    if m=='sha1msg1':
        seq = (b+a)[::-1]
        return join([seq[t]^seq[t+2] for t in (3,2,1,0)])
    if m=='sha1msg2':
        seq = b[::-1]
        for t in reversed(a):
            seq.append(rr(seq[-3]^t,31))
        return join(seq[-4:][::-1])
    if m=='sha256msg1':
        return join(v+(rr(u,7)^rr(u,18)^(u>>3)) for v,u in zip(a,a[1:]+b))
    if m=='sha256msg2':
        seq = b[:]
        for v in a:
            u = seq[-2]
            seq.append((v+(rr(u,17)^rr(u,19)^(u>>10)))&U32)
        return join(seq[4:])
    assert m=='sha256rnds2'
    A,B,C,D,E,F,G,H = b[3],b[2],a[3],a[2],b[1],b[0],a[1],a[0]
    for w in words(msg[:8]):
        t1 = H + (rr(E,6)^rr(E,11)^rr(E,25)) + ((E&F)^(~E&G)) + w
        t2 = (rr(A,2)^rr(A,13)^rr(A,22)) + ((A&B)^(A&C)^(B&C))
        A,B,C,D,E,F,G,H = (t1+t2)&U32,A,B,C,(D+t1)&U32,E,F,G
    return join([F,E,B,A])


def arithmetic(m, d, x, y, imm):
    if m.startswith('vpternlog'):
        # Index each bit of the immediate directly.
        res = 0
        for bit in range(len(d)*8):
            i = sum(((int.from_bytes(s,'little')>>bit)&1)<<pos for pos,s in enumerate((y,x,d)))
            res |= ((imm>>i)&1)<<bit
        return res.to_bytes(len(d),'little')
    if m=='vpclmulqdq':
        out = []
        for t in range(0,len(d),16):
            a = words(x[t:t+16],8)[imm&1]
            b = words(y[t:t+16],8)[(imm>>4)&1]
            v = 0
            while a:
                if a&1:
                    v ^= b
                a,b = a>>1,b<<1
            out.append(v)
        return join(out,16)
    if m in ('vpsadbw','vpmaddubsw','vpmaddwd','vpdpbusd'):
        if m=='vpsadbw':
            return join((sum(abs(a-b) for a,b in zip(x[t:t+8],y[t:t+8])) for t in range(0,len(d),8)),8)
        w = 2 if m=='vpmaddubsw' else 4
        unit = 2 if m=='vpmaddwd' else 1
        values = []
        for t in range(0,len(d),w):
            l = words(x[t:t+w],unit,unit==2)
            r = words(y[t:t+w],unit,True)
            v = sum(a*b for a,b in zip(l,r))
            if w==2:
                v = min(32767,max(-32768,v))
            if m=='vpdpbusd':
                v += words(d[t:t+4])[0]
            values.append(v)
        return join(values,w)
    if m=='vpshufb':
        return bytes(0 if v>=128 else x[(i//16)*16+(v%16)] for i,v in enumerate(y))
    if m=='vpshufd':
        return join(v for i in range(0,len(y),16)
                    for v in [words(y[i:i+16])[(imm>>(j*2))%4] for j in range(4)])
    if m=='vpermd':
        return join(words(y)[i%len(words(y))] for i in words(x))
    if m=='vpmovqd':
        return join(words(y,8))
    if m.startswith('vextract'):
        t = imm*len(d)%len(y)
        return y[t:t+len(d)]
    if m.startswith('vinsert'):
        t = imm*len(y)%len(x)
        return x[:t]+y+x[t+len(y):]
    if m in ('vaddps','vsubps','vmulps','vfmadd231ps'):
        # The generated operands have <= 14 significant bits and a common
        # scale. Python double represents the unrounded result exactly.
        floats = lambda v: unpack('<'+'f'*(len(v)//4),v)
        return b''.join(pack('<f',{'vaddps':a+b,'vsubps':a-b,'vmulps':a*b,
                                    'vfmadd231ps':a*b+c}[m])
                        for a,b,c in zip(floats(x),floats(y),floats(d)))
    if m=='vcvtdq2ps':
        return b''.join(pack('<f',v) for v in words(y,4,True))
    if m=='vpmaxuq':
        return join(map(max,words(x,8),words(y,8)),8)
    if m=='vpmaxsq':
        return join(map(max,words(x,8,True),words(y,8,True)),8)
    w = 8 if m.endswith('q') else 4
    if m in ('vpslld','vpsrld','vpsrlq'):
        return join((v<<imm if m=='vpslld' else v>>imm for v in words(y,w)),w)
    fn = {'vpxord':int.__xor__, 'vpxorq':int.__xor__, 'vporq':int.__or__,
          'vpaddd':int.__add__, 'vpaddq':int.__add__}[m]
    return join(map(fn,words(x,w),words(y,w)),w)
