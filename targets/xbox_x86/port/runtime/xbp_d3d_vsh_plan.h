/* Compile independent NV2A programs to component operations. Resolve
 * swizzles, moves, write masks, simultaneous MAC/ILU reads and r12 aliases
 * once per program. Slots 0 and 1 are zero/one; 2..65 are vertex inputs. */
enum {
    VP_CONSTANT = 16, VP_NEG, VP_RCP, VP_RCC, VP_RSQ, VP_INDEX,
    VP_INPUTS = 66,
    /* At most four constant reads, twelve negations, four MACs and one ILU. */
    VP_VALUES = VP_INPUTS + 21 * INSN_MAX
};

typedef struct VpRefs { u16 x[4]; } VpRefs;
typedef struct VpStep {
    u16 op, dest;
    VpRefs a, b;
    u16 c;
} VpStep;

typedef struct VpPlan {
    u32 n, code[INSN_MAX][4], count, inputs, writes_size, vc_hi;
    VpRefs out[13];
    VpStep steps[VP_VALUES];
} VpPlan;

static u16 vp_emit(VpPlan *p, u16 op, VpRefs a, VpRefs b, u16 c)
{
    VpStep *s = &p->steps[p->count++];
    s->op = op;
    s->a = a;
    s->b = b;
    s->c = c;
    s->dest = (u16)(VP_INPUTS + p->count - 1u);
    return s->dest;
}

static VpRefs vp_ref(u16 value)
{
    VpRefs v = {{value, value, value, value}};
    return v;
}

static VpRefs vp_swizzle(VpPlan *p, const VpRefs *r, VpRefs input, VpRefs constants,
                         u32 mux, u32 reg, u32 sw, u32 neg)
{
    VpRefs source = mux == 1 ? r[reg] : mux == 2 ? input : mux == 3 ? constants : vp_ref(0);
    VpRefs result;
    for (u32 k = 0; k < 4; k++) {
        u16 index = source.x[(sw >> (6 - 2 * k)) & 3u];
        result.x[k] = neg ? vp_emit(p, VP_NEG, vp_ref(index), vp_ref(0), 0) : index;
    }
    return result;
}

static void vp_assign(VpRefs *dst, VpRefs v, u32 mask)
{
    for (u32 k = 0; k < 4; k++)
        if (mask & (8u >> k)) dst->x[k] = v.x[k];
}

static void vp_compile(VpPlan *p, const XbpVsh *s)
{
    VpRefs r[16] = {0};
    u16 address = 0;
    p->n = s->n;
    memcpy(p->code, s->code, s->n * sizeof s->code[0]);
    p->count = p->writes_size = 0;
    memset(p->out, 0, sizeof p->out);
    p->out[3] = vp_ref(1);
    p->out[10].x[3] = 1;
    for (u32 i = 0; i < s->n; i++) {
        const u32 *ins = s->code[i];
        u32 mo = F(1, 21, 4), io = F(1, 25, 3), rr = F(3, 20, 4);
        u32 ma = F(2, 26, 2), mb = F(2, 11, 2), mc = F(3, 28, 2);
        VpRefs input, constants = {0}, m = {0}, l = {0};
        for (u32 k = 0; k < 4; k++) {
            input.x[k] = (u16)(2 + 4 * F(1, 9, 4) + k);
            if (ma == 3 || mb == 3 || mc == 3)
                constants.x[k] = vp_emit(p, VP_CONSTANT, vp_ref(F(3, 1, 1) ? address : 0),
                                         vp_ref((u16)i), (u16)k);
        }
        VpRefs a = vp_swizzle(p, r, input, constants, ma, F(2, 28, 4), F(1, 0, 8), F(1, 8, 1));
        VpRefs b = vp_swizzle(p, r, input, constants, mb, F(2, 13, 4), F(2, 17, 8), F(2, 25, 1));
        VpRefs c = vp_swizzle(p, r, input, constants, mc, F(2, 0, 2) << 2 | F(3, 30, 2), F(2, 2, 8), F(2, 10, 1));
        if (mo == 13) address = vp_emit(p, VP_INDEX, a, vp_ref(0), 0);
        else if (mo == 1) m = a;
        else if (mo >= 5 && mo <= 7) m = vp_ref(vp_emit(p, (u16)mo, a, b, 0));
        else if (mo == 8) {
            m.x[0] = 1;
            m.x[1] = vp_emit(p, 2, vp_ref(a.x[1]), vp_ref(b.x[1]), 0);
            m.x[2] = a.x[2];
            m.x[3] = b.x[3];
        } else if (mo) {
            for (u32 k = 0; k < 4; k++)
                m.x[k] = vp_emit(p, (u16)mo, vp_ref(a.x[k]), vp_ref(mo == 3 ? c.x[k] : b.x[k]),
                                 mo == 4 ? c.x[k] : 0);
        }
        if (io == 1) l = c;
        else if (io) l = vp_ref(vp_emit(p, (u16)(VP_RCP + io - 2u), c, vp_ref(0), 0));
        if (mo && mo != 13) vp_assign(&r[rr], m, F(3, 24, 4));
        if (io) vp_assign(&r[mo ? 1 : rr], l, F(3, 16, 4));
        u32 at = F(3, 3, 8);
        if (at < 13) {
            VpRefs value = F(3, 2, 1) ? l : m;
            if (at == 6 && F(3, 15, 1)) p->writes_size = 1;
            vp_assign(&p->out[at], value, F(3, 12, 4));
            if (!at) vp_assign(&r[12], value, F(3, 12, 4));
        }
        if (F(3, 0, 1)) break;
    }
    /* Trace only dependencies of fields consumed by place(). */
    u8 live[VP_VALUES] = {0};
    live[p->out[6].x[0]] = 1; /* oPts.x */
    for (u32 i = 0; i < 13; i++)
        if (i == 0 || i == 3 || i == 4 || i == 5 || i >= 9)
            for (u32 k = 0; k < (i == 5 ? 1u : 4u); k++) live[p->out[i].x[k]] = 1;
    for (u32 i = p->count; i; i--) {
        VpStep *step = &p->steps[i - 1];
        if (!live[step->dest]) continue;
        u32 op = step->op;
        live[step->a.x[0]] = 1;
        if (op >= VP_CONSTANT) continue;
        live[step->b.x[0]] = live[step->c] = 1;
        if (op >= 5 && op <= 7)
            for (u32 k = 1; k < 4; k++) live[step->a.x[k]] = live[step->b.x[k]] = 1;
    }
    p->inputs = 0;
    for (u32 i = 2; i < VP_INPUTS; i++)
        if (live[i]) p->inputs |= 1u << ((i - 2) / 4);
    /* Only live constant reads reach the generated shader. A relative read can address any register. */
    p->vc_hi = 0;
    u32 kept = 0;
    for (u32 i = 0; i < p->count; i++)
        if (live[p->steps[i].dest]) {
            const VpStep *step = &p->steps[i];
            if (step->op == VP_CONSTANT) {
                const u32 *ins = p->code[step->b.x[0]];
                u32 high = F(3, 1, 1) ? 192u : F(1, 13, 8) + 1u;
                if (high <= 192u && high > p->vc_hi) p->vc_hi = high;
            }
            p->steps[kept++] = *step;
        }
    p->count = kept;
}

/* Rewind and replay can replace a handle. Compare the complete instruction
 * stream before reuse, and always fetch live constants and declarations. */
static VpPlan *vp_plan(const XbpVsh *s)
{
    static VpPlan cache[32];
    VpPlan *p = &cache[(g_xd.vshader >> 1) & 31u];
    if (p->n != s->n || memcmp(p->code, s->code, s->n * sizeof s->code[0])) vp_compile(p, s);
    return p;
}
