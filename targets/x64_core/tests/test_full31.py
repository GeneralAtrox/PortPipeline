"""Differential replay of each instruction at its recorded IP, then VL variants."""
from test_evex import C,compare_matrix
from test_crucible_evex import encodings
from full31_reference import sample
from full31_cases import CASES
from x64.decode import decode, name
from x64.lift import operation
from iced_x86 import Encoder

COUNT = 20


def forms():
    yield from CASES
    for raw in dict.fromkeys(encodings([a for a,_ in CASES])):
        i = decode(bytes.fromhex(raw))
        if i.op0_register and i.has_op_mask and i.op_code().can_use_zeroing_masking and i.code%2:
            i.zeroing_masking = True
            enc = Encoder(64)
            enc.encode(i,0x1000)
            raw = enc.take_buffer().hex()
        yield raw,0x1000
    for raw in ('c4e1f998ca','c4e1f898ca','c5f898ca','c5f998ca','c4e27950c2'):
        yield raw,0x1000


def test_full31(tmp_path):
    assert len(CASES)==135
    instructions = [decode(bytes.fromhex(raw),ip=va) for raw,va in forms()]
    replay(tmp_path,instructions,sample,checks)


def checks(instructions,probe):
    free = next(j for j,i in enumerate(instructions) if name(i)=='ffree')
    probes = f'''
    for(u32 top=0;top<8;top++) {{
        probe.fp.ftop=top; probe.fp.fempty=0x14;
        probe.fp.st[top].sig=17;
        run(&probe,{free});
        if(probe.fp.ftop!=top || probe.fp.fempty!=(0x14u|(1u<<top)) ||
           probe.fp.st[top].sig!=17) return 4;
    }}
    '''
    probes += f"""
    volatile u32 third=0x40400000u,tiny=1;
    probe.zmm[0].d[0]=0x3f800000u;probe.zmm[20].d[0]=third;
    {probe('62a17e085ecc')}
    if(probe.fp.mxcsr!=0x1fa0 || probe.zmm[17].d[0]!=0x3eaaaaabu) return 12;
    probe.fp.mxcsr=0x1f80;probe.zmm[4].d[0]=tiny;probe.zmm[5].d[0]=0x3f800000u;
    {probe('62e15e085ded')}
    if(probe.fp.mxcsr!=0x1f82 || probe.zmm[21].d[0]!=1) return 13;
    probe.fp.mxcsr=0x1f80;
    probe.k[2]=1;probe.zmm[1].d[0]=0x3f800000u;probe.zmm[2].d[0]=0x40400000u;
    {probe('62e176ba5ec2')}
    if(probe.zmm[16].d[0]!=0x3eaaaaaau || probe.fp.mxcsr!=0x1f80) return 5;
    probe.zmm[2].q[0]=0x7ff0000000000123ull;
    {probe('62e2f51a43c2')}
    if(probe.zmm[16].q[0]!=0x7ff8000000000123ull || probe.fp.mxcsr!=0x1f80) return 6;
    {probe('62e2f50a43c2')}
    if(probe.fp.mxcsr!=0x1f81) return 7;
    probe.fp.mxcsr=0x1f80;probe.zmm[2].q[0]=1;
    {probe('62e2f50a43c2')}
    if(probe.zmm[16].q[0]!=0xc090c80000000000ull || probe.fp.mxcsr!=0x1f82) return 8;
    probe.fp.mxcsr=0x1fc0;
    {probe('62e2f50a43c2')}
    if(probe.zmm[16].q[0]!=0xfff0000000000000ull || probe.fp.mxcsr!=0x1fc0) return 9;
    probe.fp.mxcsr=0x1f80;probe.zmm[1].d[0]=0xbf400000u;
    {probe('62e37d0a08c100')}
    if(probe.zmm[16].d[0]!=0xbf800000u || probe.fp.mxcsr!=0x1fa0) return 10;
    probe.fp.mxcsr=0x1f80;probe.k[2]=0;probe.zmm[1].d[0]=0xbf800000u;
    {probe('62e17c8a51c1')}
    if(probe.zmm[16].d[0] || probe.fp.mxcsr!=0x1f80) return 11;
    probe.k[2]=1;probe.zmm[1].d[0]=0x7fffffffu;probe.zmm[2].d[0]=0xff000080u;
    probe.zmm[0].d[0]=0x80000000u;
    {probe('c4e27150c2')}
    if(probe.zmm[0].d[0]!=0x7fff8001u) return 12;
    """
    return probes


def replay(tmp_path,instructions,model,checks):
    cases = []
    with (tmp_path/'ev.bin').open('wb') as stream:
        for j,i in enumerate(instructions):
            origin = i.memory_displacement if i.is_ip_rel_memory_operand else 1<<32
            cases.append(f'case {j}: {{ origin={origin}ull; {operation(i)} }} break;')
            for seed in range(COUNT):
                stream.write(model(i,seed))
    def probe(raw):
        index = len(cases)
        cases.append(f'case {index}: {{ {operation(decode(bytes.fromhex(raw),ip=0x1000))} }} break;')
        return f'run(&probe,{index}); if(probe.trap) return 13;'

    probes = checks(instructions,probe)
    src = tmp_path/'full31.c'
    template = C.replace('static u8 data','static u64 origin; static u8 data')
    template = template.replace('0x100000000ull','origin')
    src.write_text(template.replace('CASES','\n'.join(cases)).replace('COUNT',str(COUNT))
                   .replace('TOTAL',str(len(instructions)*COUNT)).replace('PROBES',probes))
    compare_matrix(tmp_path,src,instructions,COUNT)
