/* A vertex program's VpPlan as HLSL (xbp_d3d_vsh_gv.h): one precise float per step, in the plan's order, with
 * vp_evaluate's operations (the NV2A zero rule in vm, SSE min/max/compare semantics, rcc's clamps), and place()'s
 * outputs. Included by xbp_d3d_vsh.c after the plan. */
#include <stdarg.h>
#include <stdio.h>
typedef struct GvText { char *s; size_t n, cap; } GvText;

static void gv_put(GvText *t, const char *fmt, ...)
{
    va_list ap;
    for (;;) {
        va_start(ap, fmt);
        int k = t->s ? vsnprintf(t->s + t->n, t->cap - t->n, fmt, ap) : -1;
        va_end(ap);
        if (k >= 0 && t->n + (size_t)k < t->cap) { t->n += (size_t)k; return; }
        size_t cap = t->cap ? t->cap * 2u : 65536u;
        char *s = (char *)realloc(t->s, cap);
        if (!s) return;
        t->s = s, t->cap = cap;
    }
}

static const char *gv_ref(char *o, u16 r)
{
    if (r == 0) return "0.0f";
    if (r == 1) return "1.0f";
    if (r < VP_INPUTS) sprintf_s(o, 16, "i%u.%c", (r - 2u) / 4u, "xyzw"[(r - 2u) % 4u]);
    else sprintf_s(o, 16, "t%u", r - VP_INPUTS);
    return o;
}

/* in0 .. in15 for one declaration: each input's format decoded as xbp_d3d_vsh.c's fetch does, (0, 0, 0, 1) if absent */
static void gv_fetch_hlsl(GvText *t, const u32 *types)
{
    for (u32 k = 0; k < 16u; k++) {
        u32 ty = types[k] & 255u, f = ty & 15u, n = (ty >> 4) < 4u ? ty >> 4 : 4u;
        gv_put(t, "float4 in%u(uint id) { float4 o = float4(0, 0, 0, 1);", k);
        if (types[k] & 0x10000u) {
            gv_put(t, " uint a = gin[%u].x + id * gin[%u].y;", k, k);
            if (ty == 0x72u) gv_put(t, " o.x = asfloat(ld(a)); o.y = asfloat(ld(a + 4u)); o.w = asfloat(ld(a + 8u));");
            else if (f == 2u) for (u32 j = 0; j < n; j++) gv_put(t, " o.%c = asfloat(ld(a + %uu));", "xyzw"[j], 4u * j);
            else if (f == 0u) gv_put(t, " uint c = ld(a); o = float4(tab[(c >> 16) & 255u], tab[(c >> 8) & 255u], tab[c & 255u], tab[c >> 24]);");
            else if (f == 5u || f == 1u)
                for (u32 j = 0; j < n; j++) gv_put(t, " o.%c = %s(ld(a + %uu));", "xyzw"[j], f == 5u ? "s16" : "n16", 2u * j);
            else if (f == 4u) for (u32 j = 0; j < n; j++) gv_put(t, " o.%c = tab[ld(a + %uu) & 255u];", "xyzw"[j], j);
            else if (f == 6u)
                gv_put(t, " uint v = ld(a); o.x = tab[66816u + (uint)(asint(v << 21) >> 21)]; o.y = tab[66816u + (uint)(asint(v << 10) >> 21)];"
                          " o.z = tab[68352u + (uint)(asint(v) >> 22)];");
        }
        gv_put(t, " return o; }\n");
    }
}

static char *gv_program_hlsl(const VpPlan *p, const u32 *types)
{
    GvText t = {0};
    char w[9][16];
    gv_fetch_hlsl(&t, types);
    gv_put(&t, "P vs_gv(uint id : SV_VertexID) {\n");
    for (u32 k = 0; k < 16u; k++)
        if (p->inputs & (1u << k)) gv_put(&t, "  float4 i%u = in%u(id);\n", k, k);
    for (u32 i = 0; i < p->count; i++) {
        const VpStep *s = p->steps + i;
        u32 d = s->dest - VP_INPUTS;
        const char *a = gv_ref(w[0], s->a.x[0]), *b = gv_ref(w[1], s->b.x[0]), *c = gv_ref(w[2], s->c);
        switch (s->op) {
        case VP_CONSTANT: {
            const u32 *ins = p->code[s->b.x[0]];
            if (s->a.x[0]) gv_put(&t, "  float t%u = cst(%d + a%u, %u);\n", d, (s32)F(1, 13, 8), s->a.x[0] - VP_INPUTS, s->c);
            else gv_put(&t, "  float t%u = cst(%d, %u);\n", d, (s32)F(1, 13, 8), s->c);
            break;
        }
        case VP_INDEX: gv_put(&t, "  int a%u = (int)floor(%s);\n", d, a); break;
        case VP_NEG: gv_put(&t, "  precise float t%u = -%s;\n", d, a); break;
        case VP_RCP: gv_put(&t, "  float t%u = fdiv(1.0f, %s);\n", d, a); break;
        case VP_RSQ: gv_put(&t, "  float t%u = fdiv(1.0f, fsqrt(abs(%s)));\n", d, a); break;
        case VP_RCC: gv_put(&t, "  float t%u = rcc(%s);\n", d, a); break;
        case 2: gv_put(&t, "  float t%u = vm(%s, %s);\n", d, a, b); break;
        case 3: gv_put(&t, "  precise float t%u = %s + %s;\n", d, a, b); break;
        case 4: gv_put(&t, "  precise float t%u = vm(%s, %s) + %s;\n", d, a, b, c); break;
        case 5: case 6: case 7: {
            const char *a1 = gv_ref(w[3], s->a.x[1]), *b1 = gv_ref(w[4], s->b.x[1]);
            const char *a2 = gv_ref(w[5], s->a.x[2]), *b2 = gv_ref(w[6], s->b.x[2]);
            const char *a3 = gv_ref(w[7], s->a.x[3]), *b3 = gv_ref(w[8], s->b.x[3]);
            gv_put(&t, "  precise float t%u = vm(%s, %s) + vm(%s, %s) + vm(%s, %s) + ", d, a, b, a1, b1, a2, b2);
            if (s->op == 5) gv_put(&t, "0.0f;\n");
            else if (s->op == 6) gv_put(&t, "%s;\n", b3);
            else gv_put(&t, "vm(%s, %s);\n", a3, b3);
            break;
        }
        case 9: gv_put(&t, "  float t%u = %s < %s ? %s : %s;\n", d, a, b, a, b); break;
        case 10: gv_put(&t, "  float t%u = %s > %s ? %s : %s;\n", d, a, b, a, b); break;
        case 11: gv_put(&t, "  float t%u = %s < %s ? 1.0f : 0.0f;\n", d, a, b); break;
        case 12: gv_put(&t, "  float t%u = %s >= %s ? 1.0f : 0.0f;\n", d, a, b); break;
        default: free(t.s); return NULL;
        }
    }
    static const u32 outs[] = {0, 3, 4, 5, 9, 10, 11, 12};
    for (u32 k = 0; k < 8u; k++) {
        VpRefs v = p->out[outs[k]], *o = &v;
        if (outs[k] == 5u) v.x[1] = v.x[2] = v.x[3] = 0; /* fog: only x is used, so vp_compile drops the steps of the rest */
        gv_put(&t, "  float4 o%u = float4(%s, ", outs[k], gv_ref(w[0], o->x[0]));
        gv_put(&t, "%s, ", gv_ref(w[0], o->x[1]));
        gv_put(&t, "%s, ", gv_ref(w[0], o->x[2]));
        gv_put(&t, "%s);\n", gv_ref(w[0], o->x[3]));
    }
    gv_put(&t, "  float size = %s;\n", p->writes_size ? gv_ref(w[0], p->out[6].x[0]) : "gmisc.x");
    gv_put(&t, "  float w = o0.w == 0 ? 1.0f : o0.w; float4 pos;\n"
               "  if (gflags.x & 8u) { precise float4 q = float4(o0.x * w, o0.y * w, o0.z * w, w); pos = q; }\n"
               "  else { precise float x = (fdiv(o0.x, gmisc.y) * 2.0f - 1.0f) * w, y = (1.0f - fdiv(o0.y, gmisc.z) * 2.0f) * w;\n"
               "         precise float z = fdiv(o0.z, 16777215.0f) * w; pos = float4(x, y, z, w); }\n"
               "  return gv_out(pos, o9, o10, o11, o12, pk(o3), pk(o4), o5.x, size);\n}\n");
    return t.s;
}
