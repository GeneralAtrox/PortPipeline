"""Three-compiler, full-state checks for EVEX, masks, segment and MMX forms."""
from iced_x86 import Code, Encoder, Instruction, OpCodeOperandKind
from test_evex import run_matrix, C
from crucible_reference import sample
from x64.decode import decode, name, K, R
from x64.lift import operation

FORMS = """
c5f990ca c5f9910a c5f992cb c5f993d1 c5f9900a c5f890ca c5f8910a c5f892cb c5f893d1 c5f8900a
8c4938 668cc8 8cc8 488cc8 8cd0 8cd8 8cc0 8ce0 8ce8
62817c0828e6 62617c0828f8 62e17c092802 62e17c292902 62e17cc928c2 62e17c492902 62e17d48e702
62e17e891002 62e1ff091102 62e1fd081702 62e1ed081602 62e2fdc91902 62e35529180201
62e37508210221 62e3750821c26a 62e1768910c2 62e1f70a10c2 62e17e091102 62e17e091002
62f1754966ca 62f375591f0a04 62f2754926ca 62e174d95702 62f1f5c957c2 62f174195402
62e1f5b95902 62e1f5495cca 62e1760959c2 62e174495ec2 62e27549a8c2 62e275b9ba02 62e2754940c2
62f17549f1c2 62f17549f102 62f17d8971320f 62e2f5a93bc2 62e275497fc2 62e275397e02
62e37d2904c2c9 62e3fdc905c2a6 62e275490cc2 62e2f5290dc2 62f27d4aa2049a 62f27d2aa2041a
62e27dc94cc2 62e2f509cbc2 62e27589cbc2 62e2f509cdc2 62e3f51927c200 62e2f519cbc2 62e2f589cb02
62f2fd08cbc0 62f27d284cda 62f37d2804c2c9 62f2fd083bca 62f27d487fca
""".split()
FORMS += [prefix+f'{imm:02x}' for prefix,count in [
    ('62f17449c2ca',32),('62f17609c2ca',32),('62f375491fca',8),('62e3f50927c2',16)
] for imm in range(count)]


def encodings(forms=None, *, names=None):
    """All long-mode encodings of the operations above, including m32/m64bcst."""
    names = names or {name(decode(bytes.fromhex(raw))) for raw in (forms or FORMS)}
    types = {v:k for k,v in vars(OpCodeOperandKind).items() if k.isupper()}
    bases = {'XMM':R.XMM0,'YMM':R.YMM0,'ZMM':R.ZMM0,'K':R.K0,'R32':R.EAX,'R64':R.RAX}
    for key,code in vars(Code).items():
        if not key.startswith(('EVEX_','VEX_K')):
            continue
        inst = Instruction()
        inst.code = code
        op = inst.op_code()
        if not op.mode64 or name(inst) not in names:
            continue
        for memory in range(3 if op.can_broadcast else 2):
            i = inst.copy()
            for j,kind in enumerate(op.op_kinds()):
                t = types[kind]
                if t=='IMM8':
                    i.set_op_kind(j,K.IMMEDIATE8)
                    i.immediate8 = 0x59
                elif t.startswith('MEM') or memory and t.endswith('_OR_MEM'):
                    i.set_op_kind(j,K.MEMORY)
                    i.memory_base = R.RDX
                    if t.startswith('MEM_VSIB'):
                        i.memory_index = bases[t[-1]+'MM']+3
                        i.memory_index_scale = 4
                else:
                    bank = t.split('_')[0]
                    slot = (16,1,2)[j] if bank.endswith('MM') else j+1
                    if name(i)=='vscatterdps':
                        slot = 0
                    i.set_op_register(j,bases[bank]+slot)
            if op.can_use_op_mask_register:
                i.op_mask = R.K2
            i.is_broadcast = memory==2
            enc = Encoder(64)
            enc.encode(i,0x1000)
            raw = enc.take_buffer()
            assert decode(raw).code==code
            yield raw.hex()


FORMS = list(dict.fromkeys([*FORMS,*encodings()]))


def emit(raw):
    return '{ X64Cpu *c=&probe; '+operation(decode(bytes.fromhex(raw),ip=0x1000))+' }'


def test_crucible_matrix(tmp_path):
    # A faulting scatter must expose exactly the stores already completed.
    # Observe the mask at each access to catch clearing it before the write.
    probe_map = '''
static u8 *observe(X64Cpu *c,u64 a,u32 n,int wr){
    if(!wr || n!=4 || a!=0x100000000ull+(c->k[2]==7?0:4)) abort();
    if(c->k[2]==6 && data[0]==73) exit(0);
    if(c->k[2]!=7) abort();
    return data;
}
'''
    probes = f'''
    probe.rdx=0;
    run(&probe,{FORMS.index("62e17e891002")});
    run(&probe,{FORMS.index("62e17c492902")});
    run(&probe,{FORMS.index("62f174195402")});
    run(&probe,{FORMS.index("62e1f5b95902")});
    probe.rdx=1;probe.k[1]=1;
    run(&probe,{FORMS.index("62e17c092802")});
    if(probe.trap!=14 || probe.rip!=0x1000) return 5;
    probe.trap=0;
    run(&probe,{FORMS.index("62e17d48e702")});
    if(probe.trap!=14) return 6;
    probe.trap=0;probe.fp.ftop=5;probe.fp.fempty=0xf3;
    probe.fp.st[0].sig=0x8000800080008000ull;
    {emit("0ff5c0")}
    if(probe.fp.st[0].sig!=0x8000000080000000ull || probe.fp.ftop ||
       probe.fp.fempty || probe.fp.st[0].se!=65535) return 7;
    probe.fp.st[0].sig=0x80007fff80007fffull;
    probe.fp.st[1].sig=0x0001ffff0001ffffull;
    {emit("0fe9c1")}
    if(probe.fp.st[0].sig!=0x80007fff80007fffull || probe.fp.ftop ||
       probe.fp.fempty || probe.fp.st[0].se!=65535) return 8;
    probe.zmm[2].q[0]=0x8000000000000001ull;
    run(&probe,{FORMS.index("62e2f509cdc2")});
    if(probe.fp.mxcsr!=0x1f84 || probe.zmm[16].q[0]!=0xfff0000000000000ull) return 9;
    probe.fp.mxcsr=0x1f80;
    run(&probe,{FORMS.index("62e2f519cbc2")});
    if(probe.fp.mxcsr!=0x1f80) return 10;
    probe.zmm[2].d[0]=0x80400000u;
    probe.zmm[2].d[1]=0x7f000000u;
    probe.k[1]=3;
    run(&probe,{FORMS.index("62e27dc94cc2")});
    if(probe.zmm[16].d[0]!=0xff000000u || probe.zmm[16].d[1]!=0x00400000u ||
       probe.fp.mxcsr!=0x1f80) return 13;
    probe.fp.mxcsr=0x9fc0;
    run(&probe,{FORMS.index("62e27dc94cc2")});
    if(probe.zmm[16].d[0]!=0xff800000u || probe.zmm[16].d[1] ||
       probe.fp.mxcsr!=0x9fc0) return 14;
    probe.zmm[2].q[0]=0x8000000000000001ull;
    run(&probe,{FORMS.index("62e3f50927c208")});
    if(probe.zmm[16].q[0]!=0xbff0000000000000ull || probe.fp.mxcsr!=0x9fc0) return 15;
    probe.fp.mxcsr=0x1f80;
    run(&probe,{FORMS.index("62e3f50927c208")});
    if(probe.zmm[16].q[0]!=0xfff8000000000000ull || probe.fp.mxcsr!=0x1f81) return 16;
    probe.zmm[1].d[0]=0x3f800000u;probe.zmm[2].d[0]=0x40400000u;
    probe.k[1]=1;probe.fp.mxcsr=0x1f80;
    {emit("62e174395ec2")}
    if(probe.zmm[16].d[0]!=0x3eaaaaaau || probe.fp.mxcsr!=0x1f80) return 17;
    probe.zmm[2].q[0]=0;
    probe.fp.mxcsr=0x1d80;
    probe.zmm[16].q[0]=123;
    run(&probe,{FORMS.index("62e2f509cbc2")});
    if(probe.trap!=20 || probe.rip!=0x1000 || probe.zmm[16].q[0]!=123) return 11;
    '''
    finish = f'''
    fclose(f);
    probe.rdx=0x100000000ull;probe.k[2]=0xffff0007ull;probe.map=observe;
    probe.zmm[0].d[0]=73;probe.zmm[3].d[1]=1;data[0]=0;
    run(&probe,{FORMS.index("62f27d4aa2049a")});
    return 12;
    '''
    template = C.replace('int main(void)',probe_map+'int main(void)').replace('fclose(f);return 0;',finish)
    run_matrix(tmp_path,FORMS,sample,64,probes,template)
