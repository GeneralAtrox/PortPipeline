"""Hand-encoded instruction probes with independently specified outcomes."""
from mips_compare import Vector, MASK
from n64ref.fpu import encode

BASE = 0x80000400
RET = [0x03e00008,0]


def vec(a=0,b=0):
    v = Vector()
    v.r[4:6] = [a & MASK,b & MASK]
    return v


def fp(fmt,fn,t=2,s=4,d=0):
    return 0x44000000 | fmt<<21 | t<<16 | s<<11 | d<<6 | fn


def sx(x,n=32):
    return (x % (1<<n) - ((x >> (n-1)) & 1)*(1<<n)) & MASK


def integer():
    yield "sign", [0x24820001], vec(0x7fffffff), {"r2":0xffffffff80000000}
    yield "wrap", [0x64820001], vec(MASK), {"r2":0}
    for x in (0,1,0x80000000,0x7fffffff,0xffffffff,1<<63,MASK):
        for shift in (0,1,31,32,63):
            for fn in (20,22,23):
                expected = {20:x<<shift,22:x>>shift,23:(x-(x>>63<<64))>>shift}[fn]
                yield "shift", [0x00851000+fn],vec(shift,x),{"r2":expected & MASK}
        for fn in (0,2,3):
            expected = {0:x<<1,2:(x & 0xffffffff)>>1,3:(x%2**31-(x & 2**31))>>1}[fn]
            yield "word", [0x00051040+fn],vec(0,x),{"r2":sx(expected)}
    for n in (32,64):
        low = -(1<<(n-1))
        for unsigned in (False,True):
            command = 0x0085001a + 4*(n==64) + unsigned
            tests = [(0,0,-1,0),(7,0,-1,7),(7,3,2,1)]
            if unsigned:
                tests += [(-1,2,(1<<(n-1))-1,1),(-1,0,-1,-1),(low,1,low,0)]
            else:
                tests += [(low,-1,low,0),(low,0,1,low),(-7,0,1,-7),(-7,3,-2,-1),(7,-3,-2,1)]
            for a,b,q,r in tests:
                yield "divide",[command],vec(a,b),{"lo":sx(q,n),"hi":sx(r,n)}
            for a,b in ((-1,2),(low,low),(low,-1),(0,0),(124,-37)):
                product = (a%(1<<n))*(b%(1<<n)) if unsigned else a*b
                yield "multiply",[command-2],vec(a,b),{"lo":sx(product,n),"hi":sx(product>>n,n)}
    yield "delay",[0x10850002,0x24840001,0x24020009],vec(4,4),{"r2":0,"r4":5}
    yield "annul",[0x50850002,0x24020009,0],vec(4,5),{"r2":0}
    yield "taken",[0x50850002,0x24020009,0x24020001],vec(4,4),{"r2":9}
    yield "slot entry",[0x10000000,0x24420001],vec(),{"r2":2}
    yield "loop",[0x2484ffff,0x1480fffe,0x24420001],vec(5),{"r2":5}
    yield "link",[0x03e04025,0x0c001000,0x03e02025,0x0100f825],vec(),{"r2":17,"r4":sx(BASE+12)}
    yield "jump snapshot",[0x03e00008,0x241f0001],vec(),{"r31":1}
    yield "count",[0,0,0x40024800],vec(),{"r2":1}
    yield "count after slot",[0x10000001,0,0x40024800],vec(),{"r2":1}
    yield "cause",[0x40846800,0x40026800],vec(-1),{"r2":0x300}
    tlb = [0x40845000,0x40851000,0x42000002,0x42000008,0x40020000]
    yield "tlb probe",tlb,vec(0x400001,0x47),{"r2":0}
    yield "tlb mapped",tlb+[0x3c060040,0xacc50000,0x8cc20000],vec(0x400001,0x47),{"r2":0x47}
    yield "tlb read",tlb+[0x40801000,0x42000001,0x40021000],vec(0x400001,0x47),{"r2":0x47}
    yield "cop0",[0x40846000,0x40026000],vec(0x24000000),{"r2":0x24000000}


def memory():
    buf = bytes.fromhex("81a2c3e4576a7b8c9daebfc0d1e2f304")
    old = bytes.fromhex("facade0055667788")
    addr = 0xffffffff80002000
    for n,ops in [(4,(34,38,42,46)),(8,(26,27,44,45))]:
        for k in range(n):
            for j,op in enumerate(ops):
                v = vec(addr,int.from_bytes(old,"big"))
                v.mem = dict(enumerate(buf,0x2000))
                ins = [op<<26 | 4<<21 | 5<<16 | k]
                if j<2:
                    raw = buf[k:n]+old[8-k:] if j==0 else old[-n:][:n-k-1]+buf[:k+1]
                    expect = {"r5":sx(int.from_bytes(raw,"big"),n*8)}
                else:
                    raw = old[-n:][:n-k] if j==2 else old[7-k:]
                    expect = {"writes":dict(enumerate(raw,0x2000+(k if j==2 else 0)))}
                yield "merge",ins,v,expect
            v = vec(addr+k)
            v.mem = dict(enumerate(buf,0x2000))
            yield "unaligned pair",[(ops[0]<<26)|0x850000,(ops[1]<<26)|0x850000|(n-1)],v,{
                "r5":sx(int.from_bytes(buf[k:k+n],"big"),8*n)}
    for code in (0xc0850000,0xd0850000):
        yield "sc success",[code,0x24a50007,code+0x20000000],vec(addr),{"r5":1,"byte":7}
        yield "sc conflict",[code,0xac800008,code+0x20000000],vec(addr),{"r5":0}
        yield "sc missing",[code+0x20000000],vec(addr),{"r5":0,"writes":{}}
    yield "mmio",[0xac850000,0x8c820000],vec(0xffffffffa4400000,42),{
        "r2":42,"trace":[1,0x04400000,4,42,0,0x04400000,4,42]}
    yield "mirror",[0xac850000,0x3c04a000,0x8c822000],vec(addr,-1),{"r2":MASK}


def floats():
    for fmt,n in [(20,32),(21,64)]:
        for op,width in [(32,32),(33,64)]:
            v = vec()
            v.f[4] = (-123)%(1<<n)
            yield "from integer",[fp(fmt,op,0)],v,{"f0":encode(-123,width)}
    for fmt,op,n,width in ((16,33,32,64),(17,32,64,32)):
        v = vec()
        v.f[4] = encode(-1.5,n)
        yield "convert precision",[fp(fmt,op,0)],v,{"f0":encode(-1.5,width)}
    for truth in (False,True):
        v=vec()
        v.fcsr = int(truth)<<23
        yield "bc1tl",[0x45030002,0x24020007,0],v,{"r2":7 if truth else 0}
    yield "odd",[0x44842800,0x44852000,fp(17,6,0)],vec(0x3ff00000,3),{"f0":0x3ff0000000000003}
    v = vec(0x123456789abcdef)
    v.status |= 1<<26
    yield "fr1",[0x44a42800,0x44222800],v,{"f5":v.r[4],"r2":v.r[4],"f4":0}
    for n,fmt in ((32,16),(64,17)):
        cases = [(0,0),(-1,-1),(1.99,1),(-1.99,-1),(-2147483648,-2147483648),
                 (2147483648,2147483647),(-4294967296,2147483647),(float("nan"),2147483647),
                 (float("inf"),2147483647),(-float("inf"),2147483647)]
        for x,y in cases:
            v = vec()
            v.f[4] = encode(x,n)
            yield "saturate" if x==2147483648 and n==32 else "trunc",[fp(fmt,13,0)],v,{"f0":y&0xffffffff}
        for x,answers in ((2.5,[2,2,3,2]),(-3.5,[-4,-3,-3,-4]),(3.5,[4,3,4,3])):
            for mode,y in enumerate(answers):
                for op in (36,12+mode,37,8+mode):
                    v = vec()
                    v.f[4],v.fcsr = encode(x,n),mode
                    width = 64 if op<12 or op==37 else 32
                    yield "round",[fp(fmt,op,0)],v,{"f0":y%(1<<width)}
        for op,y in enumerate([6,2,8,2,2,4,4,-4]):
            v = vec()
            v.f[4],v.f[2] = encode(4,n),encode(2,n)
            yield "arithmetic",[fp(fmt,op,2 if op<4 else 0)],v,{"f0":encode(y,n)}
        for op in range(48,64):
            v = vec()
            v.f[4],v.f[2] = encode(1,n),encode(2,n)
            yield "compare",[fp(fmt,op)],v,{"fcsr":0x800000 if op&4 else 0}
        v = vec()
        v.fcsr = 1<<24
        v.f[4] = 1
        yield "flush",[fp(fmt,0)],v,{"f0":0}


def probes():
    yield from integer()
    yield from memory()
    yield from floats()
