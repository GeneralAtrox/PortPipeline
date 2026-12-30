/* EndCommandBuffer links the recorded snapshots. The recording worker never
 * touches the immediate context. Replay supplies the inherited constants. */
#include "xb_cb_upload.h"

static __declspec(thread) const CbList *t_batch_list;
static __declspec(thread) unsigned t_batch_at;

static void cb_link_draws(CbList *list)
{
    unsigned next = list->n;
    if (!cb_delta_on()) return;
    for (unsigned i = list->n; i-- > 0;) {
        if (!list->call[i].snap) continue;
        list->call[i].next_draw = next;
        next = i;
    }
}

u64 xb_cb_draw_id(void)
{
    return t_batch_list ? ((u64)t_batch_list->end_seq << 32) | t_batch_at : 0;
}

/* Start with the current draw's decoded registers. Apply only the next
 * deltas belonging to these two float banks. Setters, nested lists and
 * shader masks can change the answer. The GPU side checks every byte
 * against the actual draw before binding a staged offset. */
void xb_cb_stage(XbCbUpload *batch, u32 vertex_bytes, u32 pixel_bytes)
{
    const CbList *list = t_batch_list;
    unsigned at = t_batch_at;
    const u32 start = XB_D3D_FLOAT_OFFSET - CB_SNAP_AT;
    const __m128i swap = _mm_setr_epi8(3,2,1,0,7,6,5,4,11,10,9,8,15,14,13,12);
    batch->count = 0;
    if (!list || list->call[at].next_draw >= list->n) return;
    batch->size[0] = vertex_bytes;
    batch->size[1] = pixel_bytes;
    batch->stride = vertex_bytes + pixel_bytes;
    memcpy(batch->data, xb_gpu_constants(0), vertex_bytes);
    memcpy(batch->data + vertex_bytes, xb_gpu_constants(1), pixel_bytes);
    batch->id[0] = xb_cb_draw_id();
    batch->count = 1;
    while (batch->count < XB_BATCH_DRAWS) {
        at = list->call[at].next_draw;
        if (at >= list->n) break;
        u32 snap = list->call[at].snap, n;
        const u8 *rec = list->dchunk[snap >> 16] + (snap & 0xfffcu);
        u8 *dst = batch->data + batch->count * batch->stride;
        memcpy(dst, dst - batch->stride, batch->stride);
        memcpy(&n, rec, sizeof n);
        for (u32 j = 0; j < n; j++) {
            u32 r, offset, bank;
            memcpy(&r, rec + 4u + j * 20u, 4);
            offset = r * 16u - start;
            bank = offset >> 12;
            if (bank > 1 || (offset & 4095u) >= batch->size[bank]) continue;
            __m128i v = _mm_loadu_si128((const __m128i *)(rec + 8u + j * 20u));
            _mm_storeu_si128((__m128i *)(dst + bank * vertex_bytes + (offset & 4095u)), _mm_shuffle_epi8(v, swap));
        }
        batch->id[batch->count++] = (u64)list->end_seq << 32 | at;
    }
}
