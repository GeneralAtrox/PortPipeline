/* Private Dreamcast snapshot list storage. The native TA buffers are
 * guest-owned and can be reused as soon as a submission returns. */
#ifndef DC_QA_LISTS_H
#define DC_QA_LISTS_H
#include "ta_parse.h"

typedef struct {
    PvrPackHeader header;
    PvrPass passes[PVRX_MAX_PASSES];
    u32 *owned[PVRX_MAX_PASSES][PVRX_LISTS];
} Submission;

static void release_lists(Submission *sub)
{
    for (u32 p = 0; p < sub->header.pass_count; p++)
        for (u32 l = 0; l < PVRX_LISTS; l++) free(sub->owned[p][l]);
    memset(sub, 0, sizeof *sub);
}

/* Walk whole parameters. A vertex's second half can look like a PCW.
 * Modifier lists cannot start sprites, even the SDK's dummy ones. */
static int pack_list(PvrPass *pass, u32 l, u32 **owned)
{
    u32 start = pass->start[l], end = pass->end[l], n = end - start;
    if (!n) return 1;
    if (end < start || n % 32u || n > UINT32_MAX - 32u) return 0;
    const u32 *src = (const u32 *)(uintptr_t)start;
    u32 *dst = *owned = malloc(n + 32u);
    if (!dst) return 0;
    u32 out = 0, vertex = 8, last = 0;
    int mod = (l & 1u) != 0, skip = 0;
    for (u32 i = 0; i < n / 4u;) {
        u32 pcw = src[i], type = pcw >> 29, words = 8;
        if (type == PARA_END) {
            skip = 0;
            vertex = 8;
        } else if (type == PARA_POLY || type == PARA_SPRITE) {
            skip = mod && type == PARA_SPRITE;
            u32 col = (pcw >> PCW_COL_SHIFT) & 3u;
            if (!mod && type == PARA_POLY && col == 2u && (pcw & (PCW_VOLUME | PCW_OFFSET))) words = 16;
            int wide = (pcw & PCW_TEXTURE) && (col == 1u || (pcw & PCW_VOLUME));
            vertex = mod || type == PARA_SPRITE || wide ? 16u : 8u;
            pcw = (pcw & ~0x07000000u) | (l << 24);
        } else if (type == PARA_VERTEX) words = vertex;
        if (words > n / 4u - i) return 0;
        if (!skip || (type != PARA_SPRITE && type != PARA_VERTEX)) {
            memcpy(dst + out, src + i, words * 4u);
            dst[out] = pcw;
            out += words;
            last = type;
        }
        i += words;
    }
    if (last) memset(dst + out, 0, 32), out += 8;
    pass->start[l] = (u32)(uintptr_t)dst;
    pass->end[l] = pass->start[l] + out * 4u;
    return 1;
}

static int pack_lists(Submission *sub, const PvrPass *passes, u32 count, u32 frame)
{
    if (count > PVRX_MAX_PASSES) return 0;
    pvr_pack_header(&sub->header, frame, count);
    PvrState *r = &sub->header.regs;
    if (r->clip[2] >= 640u) r->clip[2] = 639u;
    if (r->clip[3] >= 480u) r->clip[3] = 479u;
    for (u32 p = 0; p < count; p++) {
        sub->passes[p] = passes[p];
        for (u32 l = 0; l < PVRX_LISTS; l++)
            if (!pack_list(&sub->passes[p], l, &sub->owned[p][l])) return 0;
    }
    return 1;
}
#endif
