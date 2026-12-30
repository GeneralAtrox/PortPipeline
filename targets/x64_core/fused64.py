"""Integer significands for independently checking FMA3 and half conversions.

No intermediate host float or double rounding. Inputs and results are bits.
"""
FORMAT = {16:(5,10), 32:(8,23), 64:(11,52)}


def unpack(bits, width, daz=False):
    e, f = FORMAT[width]
    exponent = (bits >> f) & ((1 << e)-1)
    frac = bits & ((1 << f)-1)
    sign = bits >> (width-1)
    if exponent == (1 << e)-1:
        return sign, frac, None
    if exponent:
        frac |= 1 << f
    elif daz:
        frac = 0
    return sign, frac, max(1,exponent)-((1 << (e-1))-1)-f


def rounded(sign, magnitude, power, width, mode=0, ftz=False):
    e, f = FORMAT[width]
    bias = (1 << (e-1))-1
    top = sign << (width-1)
    if not magnitude:
        return top
    exponent = max(1-bias, magnitude.bit_length()-1+power)
    drop = exponent-f-power
    if drop > 0:
        q, remainder = divmod(magnitude, 1 << drop)
        half = 1 << (drop-1)
        if mode == 0:
            q += remainder > half or (remainder == half and (q & 1))
        elif remainder and mode == 2-sign:
            q += 1
    else:
        q = magnitude << -drop
    if q >= 2 << f:
        q >>= 1
        exponent += 1
    if exponent > bias:
        inf = ((1 << e)-1) << f
        return top | (inf if mode in (0,2-sign) else inf-1)
    if q < 1 << f:
        return top | (0 if ftz else q)
    return top | ((bias+exponent-1) << f)+q


def convert(bits, src, dst, mode=0, daz=False):
    s, m, k = unpack(bits, src, daz and src != 16)
    if k is not None:
        return rounded(s,m,k,dst,mode)
    e, f = FORMAT[dst]
    frac = ((m << f) >> FORMAT[src][1]) | (1 << (f-1)) if m else 0
    return (s << (dst-1)) | (((1 << e)-1) << f) | frac


def fused(x, y, z, width, negate=False, subtract=False, mxcsr=0x1f80):
    mode = mxcsr >> 13 & 3
    e, f = FORMAT[width]
    inf = ((1 << e)-1) << f
    indefinite = (1 << (width-1)) | inf | (1 << (f-1))
    a, b, c = (unpack(v,width,mxcsr & 64) for v in (x,y,z))
    for bits, (_, m, k) in zip((x,y,z), (a,b,c)):
        if k is None and m:
            return bits | (1 << (f-1))
    ps, cs = a[0] ^ b[0] ^ int(negate), c[0] ^ int(subtract)
    if a[2] is None or b[2] is None:
        if (a[2] is not None and not a[1]) or (b[2] is not None and not b[1]):
            return indefinite
        if c[2] is None and ps != cs:
            return indefinite
        return (ps << (width-1)) | inf
    if c[2] is None:
        return (cs << (width-1)) | inf
    k = min(a[2]+b[2], c[2])
    product = a[1]*b[1] << (a[2]+b[2]-k)
    addend = c[1] << (c[2]-k)
    total = (-product if ps else product)+(-addend if cs else addend)
    sign = int(total < 0) if total else ps if ps == cs else int(mode == 1)
    return rounded(sign,abs(total),k,width,mode,mxcsr & 0x8000)


def lanes(m, old, second, third, width, mxcsr):
    """FMA3 encoding order and scalar merge, including alternating add/sub."""
    bits = 64 if m.endswith('d') else 32
    mask = (1 << bits)-1
    scalar = m[-2] == 's'
    out = old & ((1 << 128)-1) & ~mask if scalar else 0
    for j in range(1 if scalar else width//bits):
        args = [(v >> (bits*j)) & mask for v in (old,second,third)]
        x, y, z = [args[int(k)-1] for k in m[-5:-2]]
        sub = ('sub' in m) if 'add' not in m else False
        if 'addsub' in m or 'subadd' in m:
            sub = (j % 2 == 0) == ('addsub' in m)
        out |= fused(x,y,z,bits,m.startswith('vfn'),sub,mxcsr) << (bits*j)
    return out
