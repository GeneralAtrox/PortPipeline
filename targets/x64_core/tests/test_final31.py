"""EVEX boundaries, active-lane exceptions and vector-width coverage for Full31."""
from iced_x86 import Encoder

from test_evex import C, run_matrix
from test_crucible_evex import encodings
from x64.decode import K, decode, name
from final31_reference import sample


NAMES = set("""
kandnb kandnw korw kshiftrb kxnorb
vaddsd vandnpd vblendmpd vcmpsd vcvtdq2pd vcvtph2ps vcvtps2dq vcvtps2ph vcvtsd2ss
vcvtss2sd vcvttpd2dq vcvttss2si vdivsd vfmadd132ss vfmadd213sd vfmadd231sd
vfmsub213ss vfnmadd132pd vfnmadd213pd vfnmadd231pd vfpclasspd vmaxpd vminpd
vminsd vmovlpd vorpd vpblendmq vpextrb vpinsrb vpinsrw vplzcntd vpmaxsd vpmovd2m
vpmovsxwd vpslld vptestnmb vrndscalepd vrndscalesd vrsqrt14pd vscatterdpd
vsqrtpd vsqrtsd vsubsd
""".split())


def encode(i):
    enc = Encoder(64)
    enc.encode(i,0x1000)
    return enc.take_buffer().hex()


def variants():
    for raw in dict.fromkeys(encodings(names=NAMES)):
        i = decode(bytes.fromhex(raw))
        yield raw
        op = i.op_code()
        if i.has_op_mask and not op.require_op_mask_register:
            plain = i.copy()
            plain.op_mask = 0
            yield encode(plain)
        if op.can_use_zeroing_masking and i.op0_kind==K.REGISTER:
            zero = i.copy()
            zero.zeroing_masking = True
            yield encode(zero)
        if i.memory_base:
            continue
        if op.can_suppress_all_exceptions:
            sae = i.copy()
            sae.suppress_all_exceptions = True
            yield encode(sae)
        if op.can_use_rounding_control:
            for rc in range(1,5):
                er = i.copy()
                er.rounding_control = rc
                yield encode(er)
        controls = {'vcmpsd':range(32),'vfpclasspd':[1<<j for j in range(8)],
                    'vrndscalesd':(0,1,2,3,4,8,0x80,255),'vcvtps2ph':range(8),
                    'kshiftrb':(0,1,7,8,255)}
        for imm in controls.get(name(i),()):
            i.immediate8 = imm
            yield encode(i)


def test_final31(tmp_path):
    forms = list(dict.fromkeys(variants()))
    ins = [decode(bytes.fromhex(raw)) for raw in forms]
    assert len(NAMES)==48 and {name(i) for i in ins}==NAMES

    def case(m,mem=False,rc=0,sae=False,bc=False,store=False,imm=None):
        return next(j for j,i in enumerate(ins) if name(i)==m and i.has_op_mask
                    and bool(i.memory_base)==mem and not i.zeroing_masking
                    and (imm is None or i.immediate8==imm)
                    and i.rounding_control==rc and i.suppress_all_exceptions==sae
                    and i.is_broadcast==bc and (i.op0_kind==K.MEMORY)==store)

    # The second scatter access faults. Only the first bit may be cleared.
    observe = """
static u8 *observe(X64Cpu *c,u64 a,u32 n,int wr){
    if(n!=8 || !wr) abort();
    if(c->k[2]==3 && a==0x100000000ull) return data;
    if(c->k[2]==2 && a==0x100000010ull && data[0]==101) exit(0);
    abort();
}
"""
    finish = f"""
    fclose(f);
    probe.map=observe;probe.k[2]=0xffff0003ull;probe.rdx=0x100000008ull;
    probe.zmm[3].d[0]=0xfffffffeu;probe.zmm[3].d[1]=2;probe.zmm[1].q[0]=101;
    run(&probe,{case('vscatterdpd',True,store=True)});
    return 22;
"""
    template = C.replace('int main(void)',observe+'int main(void)').replace('fclose(f);return 0;',finish)
    probes = f"""
    probe.rdx=0;probe.k[2]=0;
    run(&probe,{case('vcvtps2ph',True,store=True)});
    run(&probe,{case('vsqrtpd',True)});
    run(&probe,{case('vmaxpd',True,bc=True)});
    run(&probe,{case('vcvtss2sd',True)});
    if(probe.trap || probe.fp.mxcsr!=0x1f80) return 4;
    probe.rdx=0x100000000ull;probe.k[2]=1;limit=2;data[1]=0x3c;
    run(&probe,{case('vcvtph2ps',True)});
    if(probe.zmm[16].d[0]!=0x3f800000u) return 5;
    probe.zmm[1].d[0]=0x40000000;
    run(&probe,{case('vcvtps2ph',True,store=True)});
    if(data[1]!=0x40) return 6;
    probe.zmm[1].q[0]=0x3ff0000000000000ull;probe.zmm[2].q[0]=0x4008000000000000ull;
    run(&probe,{case('vdivsd',rc=3)});
    if(probe.zmm[16].q[0]!=0x3fd5555555555556ull || probe.fp.mxcsr!=0x1f80) return 7;
    probe.fp.mxcsr=0x5f80;
    run(&probe,{case('vdivsd')});
    if(probe.zmm[16].q[0]!=0x3fd5555555555556ull || probe.fp.mxcsr!=0x5fa0) return 8;
    probe.fp.mxcsr=0x1f80;probe.zmm[2].q[0]=1;
    run(&probe,{case('vaddsd')});
    if(probe.fp.mxcsr!=0x1fa2) return 9;
    probe.fp.mxcsr=0x1fc0;
    run(&probe,{case('vaddsd')});
    if(probe.fp.mxcsr!=0x1fc0) return 10;
    probe.zmm[2].q[0]=0x7ff0000000000001ull;
    run(&probe,{case('vcmpsd',sae=True)});
    if(probe.fp.mxcsr!=0x1fc0) return 11;
    run(&probe,{case('vcmpsd')});
    if(probe.fp.mxcsr!=0x1fc1) return 12;
    probe.fp.mxcsr=0x1f80;probe.zmm[1].q[0]=0x8000000000000001ull;
    run(&probe,{case('vfpclasspd',imm=32)});
    if(probe.k[1]!=1 || probe.fp.mxcsr!=0x1f80) return 14;
    probe.fp.mxcsr=0x1fc0;
    run(&probe,{case('vfpclasspd',imm=4)});
    if(probe.k[1]!=1 || probe.fp.mxcsr!=0x1fc0) return 15;
    probe.fp.mxcsr=0x1f80;probe.zmm[2].q[0]=0xbff8000000000000ull;
    run(&probe,{case('vrndscalesd',imm=8)});
    if(probe.zmm[16].q[0]!=0xc000000000000000ull || probe.fp.mxcsr!=0x1f80) return 16;
    run(&probe,{case('vrndscalesd',imm=0)});
    if(probe.fp.mxcsr!=0x1fa0) return 17;
    probe.fp.mxcsr=0x9f80;probe.zmm[1].q[0]=0x0010000000000000ull;
    probe.zmm[2].q[0]=0x4000000000000000ull;
    run(&probe,{case('vdivsd')});
    if(probe.zmm[16].q[0] || probe.fp.mxcsr!=0x9fb0) return 18;
    probe.fp.mxcsr=0x1f00;probe.zmm[16].q[0]=73;probe.zmm[2].q[0]=0xbff0000000000000ull;
    run(&probe,{case('vsqrtsd')});
    if(probe.trap!=20 || probe.rip!=0x1000 || probe.zmm[16].q[0]!=73) return 13;
    probe.trap=0;
"""
    print(len(forms),'forms')
    run_matrix(tmp_path,forms,sample,20,probes,template)
