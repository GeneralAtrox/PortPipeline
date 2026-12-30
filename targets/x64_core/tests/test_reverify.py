"""Replay every saved instruction, extending each mnemonic across vector lengths."""
from iced_x86 import Encoder
from test_full31 import replay
from test_crucible_evex import encodings
from reverify_reference import sample
from reverify_cases import CASES
from x64.decode import decode, name, K


# Additional EVEX forms reached by three EOS SDK roots in the Bannerlord plan.
EOS = [('62e3754843dd44',0x180342038),('62e3752843dd00',0x180342a26),
       ('6291954073f502',0x180344c5e),('6273fd4800f3b1',0x180345169)]


def encode(i):
    enc = Encoder(64)
    enc.encode(i,0x1000)
    return decode(enc.take_buffer(),ip=0x1000)


def variants():
    for raw,ip in EOS:
        yield decode(bytes.fromhex(raw),ip=ip)
    for b in dict.fromkeys(encodings([raw for raw,_ in CASES+EOS])):
        i = decode(bytes.fromhex(b),ip=0x1000)
        yield i.copy()
        op = i.op_code()
        if op.can_use_zeroing_masking and i.op0_kind==K.REGISTER and i.has_op_mask:
            zero = i.copy()
            zero.zeroing_masking = True
            yield encode(zero)
        if all(i.op_kind(j)!=K.MEMORY for j in range(i.op_count)):
            if op.can_suppress_all_exceptions:
                i.suppress_all_exceptions = True
                yield encode(i)
            if op.can_use_rounding_control:
                for rc in range(1,5):
                    i.rounding_control = rc
                    yield encode(i)


def checks(instructions,probe):
    def form(m,sae=False,memory=False,rc=0):
        i = next(i for i in instructions[144:] if name(i)==m and i.op_mask and
                 bool(i.memory_base)==memory and bool(i.suppress_all_exceptions)==sae and
                 i.rounding_control==rc and not i.zeroing_masking)
        enc = Encoder(64)
        enc.encode(i,0x1000)
        return probe(enc.take_buffer().hex())

    return f"""
    probe.k[2]=1; probe.zmm[2].d[0]=0xbf800000u;
    {form('vsqrtss')}
    if(probe.fp.mxcsr!=0x1f81 || probe.zmm[16].d[0]!=0xffc00000u) return 4;
    probe.fp.mxcsr=0x1f80;probe.k[2]=0;
    {form('vsqrtss')}
    if(probe.fp.mxcsr!=0x1f80) return 5;
    probe.k[2]=1;probe.zmm[1].q[0]=0x7ff0000000000001ull;
    {form('vcmppd',True)}
    if(probe.fp.mxcsr!=0x1f80) return 6;
    {form('vcmppd')}
    if(probe.fp.mxcsr!=0x1f81) return 7;
    probe.fp.mxcsr=0x1f80;probe.zmm[2].q[0]=0x7fefffffffffffffull;
    {form('vrcp14sd')}
    if(probe.fp.mxcsr!=0x1f80 || probe.zmm[16].q[0]!=0x4000000000000ull) return 8;
    probe.fp.mxcsr|=0x8000;
    {form('vrcp14sd')}
    if(probe.zmm[16].q[0]) return 9;
    probe.fp.mxcsr=0x1f80;probe.zmm[2].d[0]=0x40000000;
    {form('vsqrtss',rc=3)}
    if(probe.fp.mxcsr!=0x1f80 || probe.zmm[16].d[0]!=0x3fb504f4) return 10;
    probe.zmm[1].q[0]=probe.zmm[2].q[0]=0x3ff0000000000001ull;
    {form('vmulsd',rc=3)}
    if(probe.fp.mxcsr!=0x1f80 || probe.zmm[16].q[0]!=0x3ff0000000000003ull) return 11;
    origin=probe.rdx=0x100000000ull; data[0]=0x80;
    {form('vpmovsxbd',memory=True)}
    if(probe.zmm[16].d[0]!=0xffffff80u) return 12;
    probe.zmm[1].d[0]=0x12345678;
    {form('vpmovdb',memory=True)}
    if(data[0]!=0x78) return 14;
    probe.rdx=0;probe.k[2]=0;
    {form('vmovdqu16',memory=True)}
    {form('vgatherqps',memory=True)}
    {form('vcvtpd2ps',memory=True)}
    """


def test_reverify(tmp_path):
    instructions = [decode(bytes.fromhex(raw),ip=ip) for raw,ip in CASES]
    assert len(instructions)==144 and len({name(i) for i in instructions})==50
    instructions.extend(variants())
    print(len(instructions),'forms')
    replay(tmp_path,instructions,sample,checks)
