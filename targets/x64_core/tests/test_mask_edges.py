"""All implemented K instructions across k0..k7, plus the AVX2-backed EVEX paths."""
from random import Random
from struct import pack

from iced_x86 import Code, Encoder
from test_isa_matrix import encode
from test_evex import BASE, U64, run_matrix
from test_crucible_evex import encodings
from x64.decode import decode, name, number, size, K, R, Reg
from x64.evex import MASK
from evex_reference import join, words


def forms():
    for key,code in vars(Code).items():
        if key.startswith(('EVEX_VPSRAQ_','EVEX_VPMULLQ_')) and 'ZMM' not in key:
            for memory in (False,True):
                data = encode(code,memory)
                if 'IMM8' in key:
                    for count in (0,1,31,32,63,64,65,255):
                        yield data[:-1].hex()+f'{count:02x}'
                else:
                    yield data.hex()
    # Generate each direction of KMOV including both register encodings.
    for raw in dict.fromkeys(encodings(names=MASK)):
        i = decode(bytes.fromhex(raw))
        for reg in range(8):
            for j in range(i.op_count):
                if Reg.is_k(i.op_register(j)):
                    i.set_op_register(j,R.K0+(reg+j)%8)
            if name(i) in ('kshiftlb','kshiftrb'):
                i.immediate8 = (0,1,7,8,9,32,64,255)[reg]
            enc = Encoder(64)
            enc.encode(i,0x1000)
            yield enc.take_buffer().hex()


def sample(i,seed):
    m = name(i)
    rng = Random(i.code*1000+seed)
    r = [rng.getrandbits(64) for _ in range(16)]
    k = [rng.getrandbits(64) for _ in range(8)]
    z = [rng.randbytes(64) for _ in range(32)]
    mem = rng.randbytes(64)
    flags = 0xad7
    if i.memory_base:
        r[number(i.memory_base)] = BASE
    if seed<4:
        k = [[0,U64,j%2*U64,1<<(j*8)][seed] for j in range(8)]
    if m=='vpsraq' and i.op2_kind!=K.IMMEDIATE8:
        value = join([(0,1,31,32,63,64,65,U64)[seed%8]],8)
        if i.memory_base:
            mem = value+mem[8:]
        else:
            j = number(i.op2_register)
            z[j] = value+z[j][8:]

    def snapshot():
        return join(r+k,8)+b''.join(z)+mem+pack('<I',flags)

    def source(j):
        if i.op_kind(j)==K.MEMORY:
            return mem
        reg = i.op_register(j)
        if Reg.is_vector_register(reg):
            return z[number(reg)]
        return join([(k if Reg.is_k(reg) else r)[number(reg)]],8)

    initial = snapshot()
    dst = number(i.op0_register)
    if m.startswith('v'):
        w = size(i,0)
        a = words(source(1)[:w],8,True)
        if m=='vpsraq':
            count = i.immediate8 if i.op2_kind==K.IMMEDIATE8 else int.from_bytes(source(2)[:8],'little')
            result = [x>>min(63,count) for x in a]
        else:
            result = [x*y for x,y in zip(a,words(source(2),8))]
        z[dst] = join(result,8)+bytes(64-w)
    else:
        n = 1 << 'bwdq'.index(m[-1])
        top = 256**n-1
        b = int.from_bytes(source(1)[:n],'little')
        if 'test' in m:
            a = k[dst]&top
            zero,carry = (not (a|b),(a|b)==top) if 'or' in m else (not (a&b),not (~a&b))
            flags = (flags&~0x8d5) | (zero<<6) | carry
        elif m.startswith('kmov'):
            if i.op0_kind==K.MEMORY:
                mem = b.to_bytes(n,'little')+mem[n:]
            else:
                (k if Reg.is_k(i.op0_register) else r)[dst] = b
        elif m.startswith('knot'):
            k[dst] = top-b
        elif m=='kshiftrb':
            k[dst] = b>>i.immediate8
        elif m=='kshiftlb':
            k[dst] = (b<<i.immediate8)&top
        else:
            c = int.from_bytes(source(2)[:n],'little')
            k[dst] = {'kandn':(top-b)&c,'kand':b&c,'kor':b|c,'kxor':b^c,'kxnor':top^(b^c)}[m[:-1]]
    return initial+snapshot()


def test_mask_edges(tmp_path):
    cases = list(dict.fromkeys(forms()))
    assert {name(decode(bytes.fromhex(raw))) for raw in cases}==MASK|{'vpmullq','vpsraq'}
    run_matrix(tmp_path,cases,sample,24,'(void)probe;')
