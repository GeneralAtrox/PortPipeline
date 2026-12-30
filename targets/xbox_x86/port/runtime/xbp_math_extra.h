/* Whole XDK leaf bodies. Included once by xbp_math.c. */
static int math_ready(const XbCpu *c)
{
    if ((c->fcw & 0xf3fu) != 0x3fu && (c->fcw & 0xf3fu) != 0x23fu) return refuse(NX_FCW);
    if ((_mm_getcsr() & 0xffc0u) != 0x1f80u) return refuse(NX_HOSTMODE);
    return 1;
}

/* PC24 must round every product and sum. Reject every abnormal input or
 * intermediate before publishing anything. The final store is exact. */
static int product24(float *out, const float *a, const float *b, PortMathStatus *s)
{
    u32 csr = _mm_getcsr();
    _mm_setcsr(csr & ~63u);
    __m128 row[4];
    for (int i = 0; i < 4; ++i) row[i] = _mm_loadu_ps(b + 4*i);
    for (int i = 0; i < 4; ++i) {
        __m128 p[4];
        for (int k = 0; k < 4; ++k) p[k] = _mm_mul_ps(row[k], _mm_set1_ps(a[4*i+k]));
        _mm_storeu_ps(out + 4*i, _mm_add_ps(_mm_add_ps(p[0], p[2]), _mm_add_ps(p[1], p[3])));
    }
    u32 flags = _mm_getcsr();
    _mm_setcsr(csr);
    for (int j = 0; j < 16; ++j)
        if (!ml_f32_plain(xbp_nm_bits(a[j])) || !ml_f32_plain(xbp_nm_bits(b[j])) ||
            !ml_f32_plain(xbp_nm_bits(out[j]))) return 0;
    s->inexact = (flags >> 5) & 1u;
    s->rounded_up = 0;
    return !(flags & 31u);
}

static void matrix_writes(const XbCpu *c, XbpMathSpan *s)
{
    s[0].addr = c->esp, s[0].size = 12;
    s[1].addr = rd32(c->esp + 4), s[1].size = 64;
}

static int transpose(XbCpu *c)
{
    if (!math_ready(c)) return 0;
    if (c->fempty != 255u) return refuse(NX_STACK);
    u8 *args = span(c->esp, 12);
    if (!args) return refuse(NX_MEMORY);
    u32 dst = get(args + 4), src = get(args + 8), diff = dst - src;
    u8 *a = span(src, 64), *b = span(dst, 64);
    if (!a || !b || (src != dst && !apart(src, 64, dst, 64))) return refuse(NX_MEMORY);
    float m[16];
    memcpy(m, a, sizeof m);
    for (int i = 0; i < 16; ++i)
        if (!ml_f32_plain(xbp_nm_bits(m[i]))) return refuse(NX_OPERAND);
    c->eax = dst;
    c->edx = get(a + (diff ? 40 : 56));
    c->ecx = diff ? get(a + 60) : src;
    c->cf = dst < src, c->zf = !diff, c->sf = diff >> 31, c->pf = xb_par(diff);
    c->af = ((dst ^ src ^ diff) >> 4) & 1u;
    c->of = ((dst ^ src) & (dst ^ diff)) >> 31;
    c->fsw &= ~XF_C1;
    c->esp += 12;
    __m128 x = _mm_loadu_ps(m), y = _mm_loadu_ps(m+4), z = _mm_loadu_ps(m+8), w = _mm_loadu_ps(m+12);
    _MM_TRANSPOSE4_PS(x, y, z, w);
    _mm_storeu_ps(m, x), _mm_storeu_ps(m+4, y), _mm_storeu_ps(m+8, z), _mm_storeu_ps(m+12, w);
    xbp_dirty(b, 64);
    memcpy(b, m, 64);
    return 1;
}

static void vector_writes(const XbCpu *c, XbpMathSpan *s)
{
    matrix_writes(c, s);
    s[0].size = s[1].size = 16;
}

static int transform(XbCpu *c)
{
    if (!math_ready(c)) return 0;
    if (c->fempty != 255u) return refuse(NX_STACK);
    u8 *args = span(c->esp, 16);
    if (!args) return refuse(NX_MEMORY);
    u32 dst = get(args+4), src = get(args+8), mat = get(args+12);
    u8 *po = span(dst, 16), *pv = span(src, 12), *pm = span(mat, 64);
    if (!po || !pv || !pm || !apart(dst, 16, c->esp, 16)) return refuse(NX_MEMORY);
    float a[3], b[16], out[4];
    memcpy(a, pv, 12), memcpy(b, pm, 64);
    for (int j = 0; j < 16; ++j)
        if (!ml_f32_plain(xbp_nm_bits(b[j])) || (j < 3 && !ml_f32_plain(xbp_nm_bits(a[j]))))
            return refuse(NX_OPERAND);
    int single = !(c->fcw & 0x300u);
    u32 csr = _mm_getcsr(), up = 0;
    _mm_setcsr(csr & ~63u);
    for (int i = 0; i < 4; ++i) {
        if (single) {
            float q = a[0]*b[i] + a[1]*b[i+4];
            out[i] = (q + a[2]*b[i+8]) + b[i+12];
        } else {
            double q = (double)a[0]*b[i] + (double)a[1]*b[i+4];
            q = (q + (double)a[2]*b[i+8]) + b[i+12];
            out[i] = (float)q;
            up = fabs(out[i]) > fabs(q);
        }
    }
    u32 flags = _mm_getcsr();
    _mm_setcsr(csr);
    if (flags & 31u) return refuse(NX_HOSTFLAG);
    for (int j = 0; j < 4; ++j)
        if (!ml_f32_plain(xbp_nm_bits(out[j]))) return refuse(NX_RANGE);
    xbp_dirty(po, 16);
    memcpy(po, out, 16);
    c->fsw = (c->fsw & ~XF_C1) | (flags & XF_PE) | (up << 9);
    c->eax = c->ecx = dst, c->edx = mat, c->esp += 16;
    return 1;
}

/* __ftol2 stages the nearest integer, then corrects toward zero using
 * the sign of the residual. Preserve its dead frame and final ADC/SBB. */
int xbp_ftol2_direct(XbCpu *c)
{
    if (!math_ready(c)) return 0;
    u32 k = c->ftop, copy = (k - 1u) & 7u;
    double d;
    if (k > 7 || (c->fempty & (1u << k)) || !(c->fempty & (1u << copy))) return refuse(NX_STACK);
    if (!nx_from80(c->st[k], &d) || fabs(d) >= 0x1p30 || (d && fabs(d) < 0x1p-126))
        return refuse(NX_RANGE);
    u32 frame = (c->esp - 36u) & ~15u;
    u8 *p = direct_span(frame, c->esp - frame);
    if (!p) return refuse(NX_MEMORY);
    /* FST writes a float but FIST still sees the unrounded register.
     * When nearest != 0 the subtraction is exact in double (Sterbenz).
     * PC24 rounds it before the final store. Only that store sets C1. */
    __m128d v = _mm_set_sd(d);
    s32 nearest = _mm_cvtsd_si32(v), truncation = _mm_cvttsd_si32(v);
    double error = nearest ? d - nearest : d;
    float stored = (float)error;
    u32 up = (!nearest || (c->fcw & 0x200u)) && fabs((double)stored) > fabs(error);
    put(p + (c->esp - frame) - 4, c->ebp);
    put(p + 24, xbp_nm_bits((float)d));
    put(p + 16, (u32)nearest);
    put(p + 20, nearest < 0 ? ~0u : 0);
    c->st[copy] = nx_to80((double)nearest);
    if (nearest) {
        u32 bits = xbp_nm_bits(stored);
        put(p, bits);
        c->ecx = (bits ^ (d < 0 ? 0x80000000u : 0)) + 0x7fffffffu;
        c->st[k] = nx_to80((c->fcw & 0x200u) ? error : (double)stored);
    }
    c->eax = (u32)truncation, c->edx = truncation < 0 ? ~0u : 0;
    c->cf = c->af = nearest < 0 && !truncation, c->of = 0, c->sf = c->edx >> 31, c->zf = !c->edx, c->pf = 1;
    c->fsw = (c->fsw & ~XF_C1) | (up ? XF_C1 : 0u) |
             (d != nearest || (double)(float)d != d ? XF_PE : 0u);
    c->ftop = (k + 1u) & 7u, c->fempty |= 1u << k;
    c->esp += 4;
    return 1;
}

static void ftol_writes(const XbCpu *c, XbpMathSpan *s)
{
    s[0].addr = c->esp - 52, s[0].size = 52;
    s[1].addr = c->esp, s[1].size = 4;
}

const XbpMathRoutine xbp_math_ftol2 = {xbp_ftol2_direct, ftol_writes, xbp_ftol2_direct};
const XbpMathRoutine xbp_math_transpose = {transpose, matrix_writes, NULL};
const XbpMathRoutine xbp_math_transform = {transform, vector_writes, NULL};

/* The CRT matherr switch and the saved control word decide whether a
 * helper is pure. Keep exceptional inputs, hooks and tracing translated.
 * Use the same transcendental primitives and rounding sequence as x87. */
void xbp_math_ci_writes(const XbCpu *c, XbpMathSpan *s)
{
    s[0].addr = c->esp - 32, s[0].size = 32;
    s[1].addr = c->esp, s[1].size = 4;
}

int xbp_math_ci(XbCpu *c, u32 op, u32 pc, u32 flag)
{
    u32 power = op == 0xf1u, k = c->ftop, second = (k + 1u) & 7u;
    double a, b = 0;
    if (c->fcw != 0x27fu) return refuse(NX_FCW);
    u8 *control = span(flag, 4), *stack = span(c->esp - 32, 32);
    if (!control || !stack || !get(control) || !apart(flag, 4, c->esp - 32, 32)) return refuse(NX_MEMORY);
    if (k > 7 || (c->fempty & (1u << k)) || !nx_from80(c->st[k], &a) || fabs(a) > 1024) return refuse(NX_OPERAND);
    if (power && ((c->fempty & (1u << second)) || !(c->fempty & (1u << ((k+7)&7))) ||
                  !nx_from80(c->st[second], &b) || !(b >= 0.25 && b <= 4) || fabs(a) > 32))
        return refuse(NX_RANGE);
    if (op == 0xfau && (c->st[k].se & 0x8000u)) return refuse(NX_OPERAND);
    u32 n = power ? 20u : 12u;
    u8 *p = stack + 32 - n;
    u32 top = c->esp - n;
    if (power) xb_fxch(c, 1);
    u64 bits = xb_fst64(c);
    put(p, (u32)bits), put(p+4, (u32)(bits >> 32));
    u32 hi = (u32)(bits >> 32);
    if (power) {
        xb_fpop(c);
        u64 expbits = xb_fst64(c);
        put(p+8, (u32)expbits), put(p+12, (u32)(expbits >> 32));
        c->ecx = (u32)(expbits >> 32) & 0x7ff00000u;
        c->edx = ((u32)(expbits >> 32) & 0xffff0000u) | c->fcw;
        c->eax = hi & 0x7ff00000u;
        put(p-12, pc+118);
        xb_fld64(c, bits);
        xb_ftrans(c, 0xf1u);
        xb_fldst(c, 0);
        xb_frndint(c);
        xb_fop_st(c, XB_FSUBR, 1, 0);
        xb_fxch(c, 1);
        xb_fchs(c);
        xb_ftrans(c, 0xf0u);
        xb_fldc(c, 0);
        xb_fop_st(c, XB_FADD, 1, 0);
        xb_fpop(c);
        xb_ftrans(c, 0xfdu);
        xb_fstst(c, 1);
        xb_fpop(c);
    } else {
        c->edx = (c->edx & 0xffff0000u) | c->fcw;
        if (op == 0xfau) {
            xb_fsqrt(c);
            c->eax = hi;
        } else {
            xb_ftrans(c, op);
            c->eax = (hi & 0x7ff00000u) | xb_fnstsw(c);
        }
    }
    put(p-8, c->edx);
    put(p-4, pc + (power ? 21u : 16u));
    c->cf = c->esp < top, c->pf = xb_par(c->esp);
    c->af = ((top ^ n ^ c->esp) >> 4) & 1u;
    c->of = ((top ^ c->esp) & (n ^ c->esp)) >> 31;
    c->zf = !c->esp, c->sf = c->esp >> 31, c->esp += 4;
    return 1;
}

static int math_atan2f(XbCpu *c)
{
    if (!math_ready(c)) return 0;
    u32 y = (c->ftop - 1u) & 7u, x = (c->ftop - 2u) & 7u;
    if (!(c->fempty & (1u << y)) || !(c->fempty & (1u << x))) return refuse(NX_STACK);
    u8 *args = span(c->esp, 12);
    if (!args) return refuse(NX_MEMORY);
    float a, b;
    memcpy(&a, args+4, 4), memcpy(&b, args+8, 4);
    if (!ml_f32_plain(xbp_nm_bits(a)) || !ml_f32_plain(xbp_nm_bits(b))) return refuse(NX_OPERAND);
    c->st[x] = nx_to80(b);
    c->st[y] = nx_to80(atan2((double)a, (double)b));
    c->fempty &= ~(1u << y), c->ftop = y, c->fsw &= ~XF_C1;
    c->esp += 4;
    return 1;
}

static void atan_writes(const XbCpu *c, XbpMathSpan *s)
{
    s[0].addr = c->esp + 4, s[0].size = 4;
    s[1].addr = c->esp + 8, s[1].size = 4;
}

const XbpMathRoutine xbp_math_atan2f = {math_atan2f, atan_writes, NULL};
