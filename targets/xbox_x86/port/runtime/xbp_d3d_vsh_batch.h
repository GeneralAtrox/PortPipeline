/* Four vertices per instruction, one vertex per SSE lane. Only independent
 * programs may be interleaved. The scalar path also handles tiny draws,
 * push buffers, constant writes and the less common ILU instructions. */
typedef struct VpQuad { __m128 x[4]; } VpQuad;

static int vp_batchable(const XbpVsh *s)
{
    for (u32 i = 0; i < s->n; i++) {
        const u32 *ins = s->code[i];
        if ((F(3, 12, 4) && !F(3, 11, 1)) || F(1, 25, 3) > 4u || F(1, 21, 4) > 13u) return 0;
        if (F(3, 0, 1)) break;
    }
    return 1;
}

static __forceinline void vp_transpose(VpQuad *q)
{
    _MM_TRANSPOSE4_PS(q->x[0], q->x[1], q->x[2], q->x[3]);
}

static __forceinline __m128 vp_constant(s32 index, int viewport)
{
    if (viewport && (index == 58 || index == 59)) return _mm_set1_ps(index == 58 ? 1.f : 0.f);
    return (u32)index < 192u ? _mm_loadu_ps(g_xbp_vc[index]) : _mm_setzero_ps();
}

#include "xbp_d3d_vsh_plan.h"

/* Process a tile of up to 32 vertices per decoded operation. Each column
 * holds one component across the tile. No padding reads from guest memory. */
#define VP_GROUPS 8u
typedef struct VpColumn { __m128 data[VP_GROUPS]; } VpColumn;

static void vp_evaluate(const VpPlan *p, VpColumn *values, u32 groups, int viewport)
{
    for (u32 i = 0; i < p->count; i++) {
        const VpStep *s = p->steps + i;
        __m128 *dst = values[s->dest].data;
        const __m128 *a = values[s->a.x[0]].data, *b = values[s->b.x[0]].data;
#define VP_APPLY(expr) for (u32 j = 0; j < groups; j++) dst[j] = (expr)
        switch (s->op) {
        case VP_CONSTANT: {
            const u32 *ins = p->code[s->b.x[0]];
            if (!s->a.x[0]) {
                __m128 t = vp_constant(vp_constant_index(ins, 0), viewport);
                VP_APPLY(_mm_set1_ps(t.m128_f32[s->c]));
            } else {
                for (u32 j = 0; j < groups; j++)
                    for (u32 k = 0; k < 4; k++) {
                        s32 index = vp_constant_index(ins, a[j].m128_i32[k]);
                        __m128 t = vp_constant(index, viewport);
                        dst[j].m128_f32[k] = t.m128_f32[s->c];
                    }
            }
            break;
        }
        case VP_INDEX:
            for (u32 j = 0; j < groups; j++)
                for (u32 k = 0; k < 4; k++) dst[j].m128_i32[k] = (s32)floorf(a[j].m128_f32[k]);
            break;
        case VP_NEG: VP_APPLY(_mm_xor_ps(a[j], _mm_set1_ps(-0.f))); break;
        case VP_RCP: VP_APPLY(_mm_div_ps(_mm_set1_ps(1.f), a[j])); break;
        case VP_RSQ:
            VP_APPLY(_mm_div_ps(_mm_set1_ps(1.f), _mm_sqrt_ps(_mm_andnot_ps(_mm_set1_ps(-0.f), a[j]))));
            break;
        case VP_RCC:
            for (u32 j = 0; j < groups; j++) {
                __m128 x = _mm_div_ps(_mm_set1_ps(1.f), a[j]);
                __m128 positive = _mm_cmpgt_ps(x, _mm_setzero_ps());
                __m128 lo = _mm_set1_ps(5.42101e-20f), hi = _mm_set1_ps(1.884467e19f);
                __m128 pos = _mm_min_ps(hi, _mm_max_ps(lo, x));
                __m128 neg = _mm_max_ps(_mm_sub_ps(_mm_setzero_ps(), hi), _mm_min_ps(_mm_sub_ps(_mm_setzero_ps(), lo), x));
                dst[j] = _mm_or_ps(_mm_and_ps(positive, pos), _mm_andnot_ps(positive, neg));
            }
            break;
        case 2: VP_APPLY(vp_mul(a[j], b[j])); break;
        case 3: VP_APPLY(_mm_add_ps(a[j], b[j])); break;
        case 4: VP_APPLY(_mm_add_ps(vp_mul(a[j], b[j]), values[s->c].data[j])); break;
        case 5: case 6: case 7: {
            const VpColumn *ax = values + s->a.x[1], *ay = values + s->a.x[2];
            const VpColumn *bx = values + s->b.x[1], *by = values + s->b.x[2];
            for (u32 j = 0; j < groups; j++) {
                __m128 x = _mm_add_ps(vp_mul(a[j], b[j]), vp_mul(ax->data[j], bx->data[j]));
                x = _mm_add_ps(x, vp_mul(ay->data[j], by->data[j]));
                __m128 last = _mm_setzero_ps();
                if (s->op != 5) last = values[s->b.x[3]].data[j];
                if (s->op == 7) last = vp_mul(values[s->a.x[3]].data[j], last);
                dst[j] = _mm_add_ps(x, last);
            }
            break;
        }
        case 9: VP_APPLY(_mm_min_ps(a[j], b[j])); break;
        case 10: VP_APPLY(_mm_max_ps(a[j], b[j])); break;
        case 11: VP_APPLY(_mm_and_ps(_mm_cmplt_ps(a[j], b[j]), _mm_set1_ps(1.f))); break;
        case 12: VP_APPLY(_mm_and_ps(_mm_cmpge_ps(a[j], b[j]), _mm_set1_ps(1.f))); break;
        }
#undef VP_APPLY
    }
}

void xbp_vsh_fill(const XbpVshBatch *job, XbpHv *dst, u32 count)
{
    const XbpVsh *s = job->shader;
    /* Like s_out and the index remap, scratch belongs to the draw thread. */
    static VpColumn values[VP_VALUES];
    const VpPlan *p = vp_plan(s);
    int attenuate = !p->writes_size && g_xd.point.scale == 1u;
    f32x fallback = xbp_point_size(NULL, NULL);
    for (u32 j = 0; j < VP_GROUPS; j++) values[1].data[j] = _mm_set1_ps(1.f);
    for (u32 first = 0; first < count; first += VP_GROUPS * 4u) {
        u32 groups = (count - first + 3u) / 4u;
        if (groups > VP_GROUPS) groups = VP_GROUPS;
        for (u32 k = 0; k < 16; k++) {
            if (!(p->inputs & (1u << k)) && !(attenuate && k == 0)) continue;
            VpColumn *v = values + 2 + k * 4;
            for (u32 j = 0; j < groups; j++) {
                VpQuad q;
                if (job->base[k]) {
                    for (u32 lane = 0; lane < 4; lane++) {
                        u32 at = first + 4u * j + lane;
                        if (at >= count) at = count - 1u;
                        if (job->indices) at = job->indices[at];
                        const u8 *src = job->base[k] + (size_t)at * job->stride[k] + s->in[k].offset;
                        xbp_vsh_fetch(s->in[k].type, src, q.x[lane].m128_f32);
                    }
                    vp_transpose(&q);
                } else {
                    q.x[0] = q.x[1] = q.x[2] = _mm_setzero_ps();
                    q.x[3] = _mm_set1_ps(1.f);
                }
                for (u32 t = 0; t < 4; t++) v[t].data[j] = q.x[t];
            }
        }
        vp_evaluate(p, values, groups, job->viewport);
        for (u32 j = 0; j < groups; j++) {
            f32x vertex[4][13][4];
            for (u32 k = 0; k < 13; k++) {
                if (k == 1 || k == 2 || (k >= 6 && k <= 8)) continue;
                VpQuad q;
                for (u32 t = 0; t < 4; t++) q.x[t] = values[p->out[k].x[t]].data[j];
                vp_transpose(&q);
                for (u32 lane = 0; lane < 4; lane++) _mm_storeu_ps(vertex[lane][k], q.x[lane]);
            }
            u32 at = first + 4u * j;
            u32 lanes = count - at < 4u ? count - at : 4u;
            XbpHv packed[4];
            for (u32 lane = 0; lane < lanes; lane++) {
                f32x size = fallback;
                if (p->writes_size) size = values[p->out[6].x[0]].data[j].m128_f32[lane];
                else if (attenuate) {
                    f32x pos[3];
                    for (u32 k = 0; k < 3; k++) pos[k] = values[2 + k].data[j].m128_f32[lane];
                    size = xbp_point_size(pos, NULL);
                }
                vertex[lane][6][0] = size;
                place(vertex[lane], packed + lane, 1, job->viewport);
            }
            memcpy(dst + at, packed, sizeof *packed * lanes);
        }
    }
}
