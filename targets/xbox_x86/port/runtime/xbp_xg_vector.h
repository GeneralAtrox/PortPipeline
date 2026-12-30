/* Included by xbp_xg.c. Retain the kit's exact x87 sqrt/divide helpers
 * for the scalar tails, where a single extra spill changes the result. */
static int constant(u32 a, u32 bits, u32 frame, u32 n, u32 dst)
{
    return ram(a,4) && separate(a,4,frame,n) && separate(a,4,dst,12) && rd32(a) == bits;
}

static int bounds(const XbpXg *x, u32 frame, u32 n, u32 dst)
{
    return constant(x->low, 0xb727c5ac, frame,n,dst) && constant(x->high, 0x3727c5ac, frame,n,dst);
}

/* WithinEpsilon compares the rounded subtraction with inclusive bounds.
 * The second FCOM runs only when the first comparison passes. */
static int compare(XbCpu *c, u32 a, u32 b)
{
    if (!ml_f32_plain(a) || !ml_f32_plain(b)) return -1;
    double d;
    u32 flags = 0;
    /* A normal float minus one cannot overflow at nearest or leave a
     * subnormal difference. Between 1/2 and 2 it is exact (Sterbenz).
     * PC53 also fits both signs at exponent gaps <= 28, including a
     * carry (24+28+1 bits). Otherwise only a clear PE needs sampling. */
    u32 mag = a & 0x7fffffffu;
    if (b == 0x3f800000 && ((c->fsw & XF_PE) || (a >= 0x3f000000 && a <= 0x40000000) ||
        ((c->fcw & 0x200) && mag >= 0x31800000 && mag < 0x4e000000))) {
        d = a == b ? 0.0 : (c->fcw & 0x200) ? (double)xb_f(a) - 1.0 : (double)(xb_f(a) - 1.0f);
    } else {
        u32 csr = _mm_getcsr();
        _mm_setcsr(csr & ~63u);
        d = (c->fcw & 0x200) ? (double)xb_f(a) - xb_f(b) : (double)(xb_f(a) - xb_f(b));
        flags = _mm_getcsr();
        _mm_setcsr(csr);
        if ((flags & 31u) || (d != 0 && fabs(d) < 0x1p-126)) return -1;
    }
    double hi = xb_f(0x3727c5ac);
    int yes = d >= -hi && d <= hi;
    c->st[(c->ftop-1)&7] = xbp_nm_80(d);
    c->st[(c->ftop-2)&7] = xbp_nm_80(-hi);
    c->fsw = (c->fsw & ~XF_CC) | (flags & XF_PE) | (yes ? (d == hi ? XF_C3 : XF_C0) : 0u);
    if (yes) c->af = 0;
    test_bool(c, (u32)yes);
    return yes;
}

void xbp_xg_epsilon_writes(const XbCpu *c, XbpMathSpan *s) { (void)c; (void)s; }

static int epsilon(XbCpu *c, const XbpXg *x)
{
    if (!ram(c->esp,12) || !bounds(x,0,0,0)) return decline(NX_MEMORY);
    int result = compare(c, rd32(c->esp+4), rd32(c->esp+8));
    if (result < 0) return decline(NX_OPERAND);
    c->eax = (u32)result;
    c->esp += 12;
    return 1;
}

void xbp_xg_coord_writes(const XbCpu *c, XbpMathSpan *s)
{
    s[0].addr = c->esp-28, s[0].size = 28;
    s[1].addr = rd32(c->esp+4), s[1].size = 12;
}

void xbp_xg_normalize_writes(const XbCpu *c, XbpMathSpan *s)
{
    s[0].addr = c->esp-64, s[0].size = 76;
    s[1].addr = rd32(c->esp+4), s[1].size = 12;
}

static u32 pop32(XbCpu *c)
{
    u32 r = xb_fst32(c);
    xb_fpop(c);
    return r;
}

static void project(XbCpu *c, const XbpXg *x, u32 out, u32 w)
{
    u32 sp = c->esp;
    wr32(sp-12,w);
    wr32(sp-16,x->pc+119);
    c->ecx = out;
    xb_fldc(c,0);
    xb_fop_m32(c,XB_FDIV,w);
    if (x->scale_local) {
        /* Unoptimised operator /= stores the reciprocal once. */
        subtract(c,sp-20,8);
        wr32(sp-20,sp-4);
        wr32(sp-24,pop32(c));
        wr32(sp-28,out);
        c->edx = out;
    }
    for (u32 i = 0; i < 12; i += 4) {
        if (x->scale_local) xb_fld32(c,rd32(sp-24));
        else if (i != 8) xb_fldst(c,0);
        xb_fop_m32(c,XB_FMUL,rd32(out+i));
        wr32(out+i,pop32(c));
    }
}

static int coord(XbCpu *c, const XbpXg *x, u32 out, u32 src, int publish)
{
    u32 sp = c->esp, m = rd32(sp+12);
    if (!ram(m,64) || !separate(m,64,sp-28,44)) return decline(NX_MEMORY);
    __m128 p = _mm_mul_ps(_mm_set1_ps(xb_f(rd32(src))),vector(m));
    __m128 q = _mm_mul_ps(_mm_set1_ps(xb_f(rd32(src+4))),vector(m+16));
    __m128 r = _mm_mul_ps(_mm_set1_ps(xb_f(rd32(src+8))),vector(m+32));
    __m128 v = _mm_add_ps(_mm_add_ps(_mm_add_ps(p,vector(m+48)),q),r);
    if (!finite4(v)) return decline(NX_OPERAND);
    __m128 last = _mm_shuffle_ps(v,v,255);
    u32 w = xbp_nm_bits(_mm_cvtss_f32(last));
    int unit = compare(c, w, 0x3f800000);
    if (unit < 0) return decline(NX_OPERAND);

    memcpy(c->xmm[1], &q, 16);
    memcpy(c->xmm[2], &last, 16);
    memcpy(c->xmm[3], &r, 16);
    store(out,&v,12);
    u32 frame[] = {x->pc+100, w, 0x3f800000, w, c->ebp};
    store(sp-20,frame,sizeof frame);
    c->ecx = m;
    if (publish) record(c,x->calls->epsilon,x->epsilon);
    if (!unit) {
        project(c,x,out,w);
        if (publish) record(c,x->scale ? x->calls->scale : x->calls->scale_local,
                            x->scale ? x->scale : x->scale_local);
    }
    c->eax = out, c->esp += 16;
    return 1;
}

static void divide_vec(XbCpu *c, const XbpXg *x, u32 src, u32 len, int publish)
{
    u32 sp = c->esp;
    xb_fld32(c,len);
    xb_fsqrt(c);
    u32 root = pop32(c);
    wr32(sp-28,root);
    wr32(sp-32,sp-16);
    wr32(sp-36,x->pc+93);
    wr32(sp-40,sp-4);
    c->ecx = src;
    xb_fldc(c,0);
    xb_fop_m32(c,XB_FDIV,root);
    if (x->divide_local) {
        subtract(c,sp-40,8);
        u32 inv = pop32(c);
        wr32(sp-44,inv);
        wr32(sp-48,src);
        for (u32 j = 0; j < 12; j += 4) {
            xb_fld32(c,inv);
            xb_fop_m32(c,XB_FMUL,rd32(src+8-j));
            wr32(sp-52-j,pop32(c));
        }
        wr32(sp-64,x->divide_local+67);
        for (u32 j = 0; j < 12; j += 4) {
            c->ecx = rd32(sp-60+j);
            wr32(sp-16+j,c->ecx);
        }
        if (publish) {
            int tr = xbp_call_enter(c,x->calls->divide_local,x->divide_local);
            int ctor = xbp_call_enter(c,x->calls->ctor,x->ctor);
            if (x->tail) record(c,x->calls->tail,x->tail);
            xbp_call_leave(c,x->ctor,ctor);
            xbp_call_leave(c,x->divide_local,tr);
        }
    } else {
        /* Only z keeps the unspilled reciprocal in the optimised form. */
        u32 inv = xb_fst32(c);
        wr32(sp-28,inv);
        xb_fop_m32(c,XB_FMUL,rd32(src+8));
        xb_fld32(c,inv);
        xb_fop_m32(c,XB_FMUL,rd32(src+4));
        xb_fld32(c,inv);
        xb_fop_m32(c,XB_FMUL,rd32(src));
        for (u32 j = 0; j < 12; j += 4) wr32(sp-16+j,pop32(c));
        if (publish) record(c,x->calls->divide,x->divide);
    }
    xbp_ticks_add(1);
}

static int normalize(XbCpu *c, const XbpXg *x, u32 out, u32 src, int publish)
{
    u32 sp = c->esp;
    if (c->df || xbp_ticks_room() <= 1) return decline(NX_TICKS);
    __m128 v = _mm_set_ps(xb_f(rd32(src+8)),xb_f(rd32(src+4)),0,xb_f(rd32(src)));
    __m128 sum = _mm_mul_ps(v,v);
    __m128 sh = _mm_shuffle_ps(sum,sum,0x32);
    sum = _mm_add_ps(sum,sh);
    sh = _mm_shuffle_ps(sh,sh,0x32);
    sum = _mm_add_ps(sum,sh);
    if (!finite4(sum)) return decline(NX_OPERAND);
    u32 len = xbp_nm_bits(_mm_cvtss_f32(sum));
    int unit = compare(c,len,0x3f800000);
    if (unit < 0) return decline(NX_OPERAND);

    memcpy(c->xmm[0],&sh,16);
    memcpy(c->xmm[1],&sum,16);
    memcpy(c->xmm[2],&v,16);
    wr32(sp-4,c->ebp);
    wr32(sp-20,c->esi);
    wr32(sp-24,c->edi);
    wr32(sp-28,0x3f800000);
    wr32(sp-32,len);
    wr32(sp-36,x->pc+39);
    wr32(sp+8,len);
    c->ecx = len, c->edx = src;
    if (publish) { record(c,x->calls->length,x->length); record(c,x->calls->epsilon,x->epsilon); }
    if (unit) {
        subtract(c,out,src);
    } else {
        c->af = ((sp-4) ^ 12u ^ (sp-16)) >> 4 & 1u;
        xb_fld32(c,len);
        xb_fcom_m32(c,0x2edbe6fe);
        xb_fpop(c);
        u32 bits = (c->fsw >> 8) & 0x41u;
        c->pf = xb_par(bits), c->zf = !bits;
        if (bits) {
            c->st[(c->ftop-1)&7] = xbp_nm_80(0);
            wr32(out,0);
            wr32(out+4,0);
            wr32(out+8,0);
            src = out;
        } else {
            divide_vec(c,x,src,len,publish);
            src = sp-16;
        }
    }
    if (out != src)
        for (u32 i = 0; i < 12; i += 4) wr32(out+i,rd32(src+i));
    c->eax = out, c->esp += 12;
    return 1;
}

static int vectors(XbCpu *c, const XbpXg *x, int publish)
{
    int norm = x->kind == XG_NORMALIZE;
    u32 frame = c->esp - (norm ? 64 : 28), n = norm ? 76 : 44;
    if (!ram(frame,n)) return decline(NX_MEMORY);
    u32 out = rd32(c->esp+4), src = rd32(c->esp+8);
    if (!ram(out,12) || !ram(src,12) || !separate(out,12,frame,n) || !separate(src,12,frame,n) ||
        !bounds(x,frame,n,out) || (x->tiny && !constant(x->tiny,0x2edbe6fe,frame,n,out)) ||
        (x->one && !constant(x->one,0x3f800000,frame,n,out))) return decline(NX_MEMORY);
    return norm ? normalize(c,x,out,src,publish) : coord(c,x,out,src,publish);
}
