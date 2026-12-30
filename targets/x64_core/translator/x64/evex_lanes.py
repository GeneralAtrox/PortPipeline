"""Generate lane operations with staged inputs, mask-aware memory and a single commit."""
from .decode import Reg, K, size
from .operands import address, lit, read, write
from .evex_shuffle import SHUFFLES, shuffle

LANES = {m:w for w,ops in [
    (1,'vptestmb vpmovb2m vpcmpub vpcmpb'),
    (2,'vpsllw vpmovw2m'),
    (4,'vorps vpord vblendmps vsqrtps vfnmsub213ps vsubss vmaxps vfmadd132ps vprord '
       'vfmsub213ps vfnmadd213ps vrndscaleps vprold vaddss vdivss vrsqrt14ps vfnmadd231ps '
       'vptestmd vpcmpud vpandd vcvttps2dq vpsllvd vpminsd vpsrld '
       'vinsertf32x4 vinsertps vpcmpgtd vpcmpd vcmpps vcmpss vxorps vandps vmulss '
       'vdivps vfmadd213ps vfmsub231ps vpmulld vpermt2ps vpermt2d vpermilps vrcp14ps vrcp28ss'),
    (8,'vaddpd vandpd vfmadd231pd vdivpd vfmadd132pd vpmuludq vgetexpsd vpminsq vbroadcastsd vxorpd vmulpd vsubpd vpminuq vpermilpd vrcp28sd vrsqrt28sd vgetmantsd')
] for m in ops.split()}
LANES.update(SHUFFLES)
LANES.update(vpaddb=1,vpcmpeqd=4,vpsubd=4,vpblendmd=4,vptestnmd=4,vpsrad=4,vpandq=8,vpsllq=8)
LANES.update(vptestnmb=1,vpmovd2m=4,vpmaxsd=4,vplzcntd=4,vpslld=4,
             vblendmpd=8,vpblendmq=8,vandnpd=8,vorpd=8,vfpclasspd=8)
SINGLE = set('vfmsub213ss vfmadd132ss vcvtps2dq vcvtsd2ss vcvtph2ps vcvttpd2dq '
             'vminps vfnmsub231ps vfnmadd132ps vfmadd213ss vfmadd231ss vrsqrt14ss '
             'vsqrtss vfnmadd213ss vfmsub132ps vminss vmaxss vcvtpd2ps'.split())
DOUBLE = set('vmaxpd vminpd vaddsd vdivsd vsubsd vminsd vsqrtpd vsqrtsd vcmpsd '
             'vfnmadd132pd vfnmadd213pd vfnmadd231pd vfmadd213sd vfmadd231sd '
             'vrndscalepd vrndscalesd vrsqrt14pd vcvtss2sd vcvtdq2pd '
             'vfmsub231pd vfmadd213pd vcmppd vfmsub213pd vrcp14pd vmulsd vcvtps2pd vrcp14sd'.split())
LANES.update(dict.fromkeys(SINGLE,4))
LANES.update(dict.fromkeys(DOUBLE,8))
LANES['vcvtps2ph'] = 2
RECIP = {'vrsqrt14pd','vrsqrt14ss','vrcp14pd','vrcp14sd','vrsqrt14ps','vrcp14ps','vrcp28ss','vrcp28sd','vrsqrt28sd'}
FP = SINGLE | DOUBLE | RECIP | set('vsqrtps vfnmsub213ps vsubss vmaxps vfmadd132ps vfmsub213ps vfnmadd213ps '
                 'vrndscaleps vaddss vdivss vfnmadd231ps vcvttps2dq vaddpd vfmadd231pd vdivpd '
                 'vfmadd132pd vgetexpsd'.split()) | {'vgetmantsd','vcmpps','vcmpss','vmulpd','vsubpd','vmulss','vdivps',
              'vfmadd213ps','vfmsub231ps'}


def floating(i,m):
    """Install the guest control bits only around active arithmetic, after mapping."""
    manual = m in RECIP or m in ('vgetmantsd','vgetexpsd','vrndscaleps','vrndscalepd','vrndscalesd')
    rc = i.rounding_control
    mx = ('0' if m in RECIP else f'((c->fp.mxcsr&0x8040u)|{(rc-1)<<13}u)' if rc
          else '(c->fp.mxcsr&0xe040u)')
    start = f'u32 saved=_mm_getcsr(); _mm_setcsr(0x1f80u|{mx}); '
    if manual:
        start += 'u32 raised=0; '
    status = 'raised' if manual else '(_mm_getcsr()&63u)'
    if rc or i.suppress_all_exceptions or (m in RECIP and '14' in m):
        return start,'_mm_setcsr(saved); '
    return start,f'if(!xev_status(c,saved,{status},{lit(i.ip)})) return; '


def expression(m,x,y,old,imm,w):
    if m=='vfpclasspd':
        return f'xev_class64({y},{imm},c->fp.mxcsr)'
    if m=='vplzcntd':
        return f'(u32)__lzcnt({y})'
    if m=='vpmaxsd':
        return f'(s32){x}>(s32){y}?{x}:{y}'
    if m=='vandnpd':
        return f'~{x}&{y}'
    if m=='vorpd':
        return f'{x}|{y}'
    if m in ('vrndscalepd','vrndscalesd'):
        return f'xev_roundscale64({y},{imm},c->fp.mxcsr,&raised)'
    if m in ('vmaxpd','vminpd','vminsd'):
        return f'xev_limit64({x},{y},{int(m=="vmaxpd")})'
    if m in ('vsqrtpd','vsqrtsd'):
        return f'xev_sqrt64({y})'
    if m=='vpaddb':
        return f'(u8)({x}+{y})'
    if m=='vpsubd':
        return x+'-'+y
    if m=='vpcmpeqd':
        return x+'=='+y
    if m in ('vptestnmd','vptestnmb'):
        return f'(({x}&{y})==0)'
    if m in ('vcmppd','vcmpsd'):
        a,b = (f'_mm_castsi128_pd(_mm_cvtsi64_si128((s64){v}))' for v in (x,y))
        return f'(_mm_movemask_pd(_mm_cmp_sd({a},{b},{imm&31}))&1)'
    if m in ('vpmovb2m','vpmovw2m','vpmovd2m'):
        return f'{y}>>{w*8-1}'
    if m in ('vptestmb','vptestmd'):
        return f'(({x}&{y})!=0)'
    if m in ('vpcmpd','vpcmpgtd','vpcmpud','vpcmpub','vpcmpb'):
        op = ('==','<','<=',None,'!=','>=','>',None)[6 if m=='vpcmpgtd' else imm&7]
        cast = '' if 'u' in m else f'(s{8*w})'
        return f'({cast}{x}{op}{cast}{y})' if op else str((imm>>2)&1)
    if m in ('vcmpps','vcmpss'):
        return (f'(_mm_movemask_ps(_mm_cmp_ss(_mm_set_ss(xb_f({x})),'
                f'_mm_set_ss(xb_f({y})),{imm&31}))&1)')
    if m in ('vorps','vpord','vpandd','vandpd','vpandq'):
        return x+('|' if m in ('vorps','vpord') else '&')+y
    if m in ('vpminsd','vpminsq'):
        return f'(s{w*8}){x}<(s{w*8}){y}?{x}:{y}'
    if m=='vpmuludq':
        return f'(u64)(u32){x}*(u32){y}'
    if m in ('vblendmps','vpblendmd','vblendmpd','vpblendmq'):
        return y
    if m=='vpsllvd':
        return f'{y}<32?{x}<<{y}:0'
    if m in ('vprord','vprold'):
        return f'{"_rotr" if m=="vprord" else "_rotl"}({y},{imm&31})'
    if m in ('vxorps','vxorpd','vandps','vpmulld'):
        return x+{'vandps':'&','vpmulld':'*'}.get(m,'^')+y
    if m=='vpminuq':
        return f'{x}<{y}?{x}:{y}'
    if m=='vbroadcastsd':
        return y
    if m=='vgetexpsd':
        return f'xev_exponent({y},c->fp.mxcsr,&raised)'
    if m=='vrndscaleps':
        return f'xev_roundscale({y},{imm},c->fp.mxcsr,&raised)'
    if m in ('vaddpd','vdivpd','vaddsd','vdivsd'):
        return f'xev_pd({x},{y},0,{int(m.startswith("vdiv"))})'
    if m.startswith(('vfm','vfnm')):
        a,b,d = (old,y,x) if '132' in m else (x,old,y) if '213' in m else (x,y,old)
        mode = 2*int('fnm' in m)+int('sub' in m)
        if w==8:
            return f'xev_pd({a},{b},{d},{2+mode})'
        return f'xev_fused({a},{b},{d},{mode})'
    if m in ('vsqrtps','vsqrtss'):
        return f'xb_u(_mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(xb_f({y})))))'
    if m=='vcvttps2dq':
        return f'(u32)_mm_cvttss_si32(_mm_set_ss(xb_f({y})))'
    if m in ('vmulpd','vsubpd','vmulsd','vsubsd'):
        return f'xev_double({x},{y},{int(m.startswith("vmul"))})'
    if m in ('vmulss','vdivps','vdivss','vsubss','vaddss','vmaxps','vmaxss','vminss','vminps'):
        fn = {'vmulss':'xsse_mul_ss','vsubss':'_mm_sub_ss','vaddss':'xsse_add_ss',
              'vmaxps':'_mm_max_ss','vmaxss':'_mm_max_ss','vminss':'_mm_min_ss','vminps':'_mm_min_ss'}.get(m,'_mm_div_ss')
        return f'xb_u(_mm_cvtss_f32({fn}(_mm_set_ss(xb_f({x})),_mm_set_ss(xb_f({y})))))'
    if m in RECIP:
        return (f'(u{w*8})xev_recip({y},{int(w==4)},{int(m.startswith("vrsqrt"))},'
                f'{int("28" in m)},c->fp.mxcsr,&raised)')
    if m=='vgetmantsd':
        return f'xev_mant({y},{imm},c->fp.mxcsr,&raised)'
    raise AssertionError(m)


CONVERT = {'vcvtpd2ps':(8,4), 'vcvtps2pd':(4,8), 'vcvtdq2pd':(4,8),
           'vcvttpd2dq':(8,4), 'vcvtph2ps':(2,4), 'vcvtps2ph':(4,2),
           'vcvtss2sd':(4,8), 'vcvtsd2ss':(8,4)}


def conversion(i,m,dst,z,mask,zero):
    src,w = CONVERT[m]
    scalar = i.op_count==3 and m.endswith(('ss','sd'))
    count = 1 if scalar else (16<<i.op_code().l)//max(w,src)
    bc = i.is_broadcast
    field = {2:'w',4:'d',8:'q'}
    out = field[w]
    setup = 'X64Vector r='+(z(i.op1_register) if scalar else '{0}')+'; '
    j = 2 if scalar else 1
    if i.op_kind(j)==K.MEMORY:
        setup += (f'X64Vector mem={{0}}; xev_load(c,&mem,{address(i)},{count*src},'
                  f'{src},{mask},{int(bc)},{count*src}); ')
        v = 'mem'
    else:
        v = z(i.op_register(j))
    x = f'{v}.{field[src]}[{0 if bc else "j"}]'
    if src==8:
        a = f'_mm_castsi128_pd(_mm_cvtsi64_si128((s64){x}))'
        value = (f'(u32)_mm_cvttsd_si32({a})' if m=='vcvttpd2dq' else
                 f'xb_u(_mm_cvtss_f32(_mm_cvtsd_ss(_mm_setzero_ps(),{a})))')
    elif src==2:
        value = f'xb_u(_mm_cvtss_f32(_mm_cvtph_ps(_mm_cvtsi32_si128({x}))))'
    elif w==2:
        value = f'(u16)_mm_cvtsi128_si32(_mm_cvtps_ph(_mm_set_ss(xb_f({x})),{i.immediate8&7}))'
    else:
        a = (f'_mm_cvtsi32_sd(_mm_setzero_pd(),(s32){x})' if m=='vcvtdq2pd' else
             f'_mm_cvtss_sd(_mm_setzero_pd(),_mm_set_ss(xb_f({x})))')
        value = f'(u64)_mm_cvtsi128_si64(_mm_castpd_si128({a}))'
    start,end = floating(i,m)
    code = (setup+start+f'for(u32 j=0;j<{count};++j) if(({mask}>>j)&1) {{ r.{out}[j]={value}; '
            +f'XFP_OBSERVE(u{max(32,w*8)},(u{max(32,w*8)})r.{out}[j]); '+'} '+end)
    if i.op0_kind==K.MEMORY:
        return code+f'(void)xev_move(c,&r,{address(i)},{count*w},{w},{mask},0,1,0,{lit(i.ip)});'
    if scalar:
        inactive = '0' if zero else f'{dst}.{out}[0]'
        if i.has_op_mask:
            code += f'if(!({mask}&1)) r.{out}[0]={inactive}; '
        return code+f'xev_commit(&{dst},&r,16,{w},UINT64_MAX,0);'
    return code+f'xev_commit(&{dst},&r,{count*w},{w},{mask},{zero});'


def lanes(i,m,dst,z,mask,zero):
    if m in CONVERT:
        return conversion(i,m,dst,z,mask,zero)
    w = LANES[m]
    field = {1:'b',2:'w',4:'d',8:'q'}[w]
    scalar = m in FP and m.endswith(('ss','sd'))
    compare = Reg.is_k(i.op0_register)
    n = w if scalar else size(i,int(compare))
    if m=='vfpclasspd':
        n = 16<<i.op_code().l
    count = n//w
    immediate = i.op_kind(i.op_count-1)==K.IMMEDIATE8
    imm = i.immediate8 if immediate else 0
    last = i.op_count-1-int(immediate)
    memory = i.op_kind(last)==K.MEMORY
    bc = m=='vbroadcastsd' or i.is_broadcast
    lines = [f'u64 active={mask}&{lit((1<<count)-1)};']
    if memory:
        length = w if bc else size(i,last)
        lines.append('X64Vector mem={0};')
        # SDM table 2-45: E4NF/E6NF operands lack element fault suppression.
        # For VPSLLW this applies to the shared m128 count, not the imm8 form.
        if (m in SHUFFLES or m in ('vpermt2ps','vpermt2d','vpermilps','vpermilpd','vinsertf32x4','vinsertps')
                or (m in ('vpsllw','vpsrld','vpsrad','vpsllq','vpslld') and not immediate)):
            lines.append(f'memcpy(&mem,c->map(c,{address(i)},{length},0),{length});')
        else:
            lines.append(f'xev_load(c,&mem,{address(i)},{length},{w},active,{int(bc)},{n});')
        rhs = 'mem'
    else:
        rhs = z(i.op_register(last))
    lhs = z(i.op1_register) if last==2 else rhs
    x,y = f'{lhs}.{field}[j]',f'{rhs}.{field}[{0 if bc else "j"}]'
    old = f'{dst}.{field}[j]'
    if compare:
        lines.append('u64 bits=0;')
    else:
        upper = dst if m.startswith(('vfm','vfnm')) else lhs
        lines.append('X64Vector r='+ (upper if scalar else '{0}')+';')
    if m in FP:
        start,end = floating(i,m)
        lines.append(start)
    if m in ('vpsllw','vpsrld','vpsrad','vpsllq','vpslld'):
        lines.append(f'u64 shift={imm if immediate else rhs+".q[0]"};')
    lines.append(f'for(u32 j=0;j<{count};++j) {{ if(!((active>>j)&1)) continue;')
    if m in SHUFFLES:
        value = shuffle(i,m,lhs,rhs,dst,count,imm)
    elif m=='vcvtps2dq':
        # In particular an unmasked broadcast can otherwise be evaluated
        # once before LDMXCSR, losing precision flags and guest rounding.
        lines.append(f'volatile u32 value={y};')
        value = '(u32)_mm_cvtss_si32(_mm_set_ss(xb_f(value)))'
    elif m=='vpslld':
        value = f'shift<32?{y if immediate else x}<<(u32)shift:0'
    elif m=='vpsllq':
        value = f'shift<64?{y if immediate else x}<<(u32)shift:0'
    elif m=='vpsrad':
        value = f'(u32)((s32){y if immediate else x}>>(shift<32?(u32)shift:31u))'
    elif m=='vpsrld':
        value = f'shift<32?{y if immediate else x}>>(u32)shift:0'
    elif m=='vpsllw':
        value = f'(u16)(shift<16?(u32){x}<<(u32)shift:0)'
    elif m=='vinsertf32x4':
        value = f'j/4=={imm&(n//16-1)}?{rhs}.d[j&3]:{x}'
    elif m=='vinsertps':
        value = (f'({imm&15}u>>j)&1?0:j=={(imm>>4)&3}?'
                 f'{rhs}.d[{0 if memory else imm>>6}]:{x}')
    elif m in ('vpermt2ps','vpermt2d'):
        lines.append(f'u32 pos={x}&{count-1};')
        value = f'({x}&{count})?{rhs}.d[{"0" if bc else "pos"}]:{dst}.d[pos]'
    elif m.startswith('vpermil'):
        if immediate:
            idx = (f'(({imm}u>>(2*(j&3)))&3)' if w==4 else f'(({imm}u>>j)&1)')
        else:
            idx = f'({y}&3)' if w==4 else f'(({y}>>1)&1)'
        pos = '0' if immediate and bc else f'(j&~{16//w-1}u)+{idx}'
        value = f'{lhs}.{field}[{pos}]'
    else:
        value = expression(m,x,y,old,imm,w)
    lines.append(f'bits|=(u64)({value})<<j;' if compare else f'r.{field}[j]={value};')
    # Keep the FP operation inside the guest MXCSR window. Without a data
    # dependency, optimizers can move scalar arithmetic past STMXCSR.
    if m in FP and m not in RECIP and m not in ('vgetmantsd','vgetexpsd','vrndscaleps','vrndscalepd','vrndscalesd'):
        lines.append('XFP_OBSERVE(u64,bits);' if compare else f'XFP_OBSERVE(u{8*w},r.{field}[j]);')
    lines.append('}')
    if m in FP:
        lines.append(end)
    if compare:
        lines.append(f'{dst}=bits;')
    elif m in ('vblendmps','vpblendmd','vblendmpd','vpblendmq') and not zero:
        lines.append(f'for(u32 j=0;j<{count};++j) if(!((active>>j)&1)) r.{field}[j]={lhs}.{field}[j];')
        lines.append(f'xev_commit(&{dst},&r,{n},{w},UINT64_MAX,0);')
    elif scalar:
        inactive = '0' if zero else f'{dst}.{field}[0]'
        lines.append(f'if(!active) r.{field}[0]={inactive}; xev_commit(&{dst},&r,16,{w},UINT64_MAX,0);')
    else:
        lines.append(f'xev_commit(&{dst},&r,{n},{w},active,{zero});')
    return ' '.join(lines)


def scalar_fp(i,m,z):
    start,end = floating(i,m)
    if m=='vcvttss2si':
        w = size(i,0)*8
        src = read(i,1) if i.op1_kind==K.MEMORY else z(i.op1_register)+'.d[0]'
        # Keep clang-cl from hoisting the truncation above LDMXCSR.
        return (f'u32 input=(u32){src}; '+start+'volatile u32 value=input; '+
                f'u{w} v=(u{w})_mm_cvttss_si{w}(_mm_set_ss(xb_f(value))); '
                +f'XFP_OBSERVE(u{w},v); '+end+write(i,0,'v'))
    if m=='vcvtsi2ss':
        w = size(i,2)
        fn = '_mm_cvtsi64_ss' if w==8 else '_mm_cvtsi32_ss'
        return (f's{8*w} value=(s{8*w}){read(i,2)}; X64Vector r={z(i.op1_register)}; '
                +start+f'r.d[0]=xb_u(_mm_cvtss_f32({fn}(_mm_setzero_ps(),value))); '
                +'XFP_OBSERVE(u32,r.d[0]); '+end+f'xev_commit(&{z(i.op0_register)},&r,16,4,UINT64_MAX,0);')
    w = 8 if m.endswith('d') else 4
    field = 'q' if w==8 else 'd'
    cast = '_mm_castsi128_pd(_mm_cvtsi64_si128((s64){}))' if w==8 else '_mm_set_ss(xb_f({}))'
    left = z(i.op0_register)+'.'+field+'[0]'
    right = read(i,1) if i.op1_kind==K.MEMORY else z(i.op1_register)+'.'+field+'[0]'
    return (f'u{8*w} y=(u{8*w}){right}; '+start+
            f'u32 flags=xsse_{m[1:]}({cast.format(left)},{cast.format("y")}); '
            +end+'xflags(c,STATUS,flags);')
