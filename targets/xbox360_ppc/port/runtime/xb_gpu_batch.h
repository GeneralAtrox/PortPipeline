/* One contiguous no-overwrite allocation for up to eight recorded draws.
 * ring_flush ends the map before the first draw uses it. Never read mapped
 * upload memory back. The ordinary ring remains available for a miss. */
#include "xb_cb_upload.h"
static XbCbUpload s_batch;
static UINT s_batch_first, s_batch_gen, s_batch_row;

static int batch_enabled(void)
{
    static int on = -1;
    if (on < 0) { const char *e = getenv("XB_CB_COALESCE"); on = !(e && *e == '0'); }
    return on;
}

static void batch_begin(UINT vs, UINT ps)
{
    u64 id;
    s_batch_row = XB_BATCH_DRAWS;
    if (!batch_enabled() || !ring_batch() || (id = xb_cb_draw_id()) == 0) return;
    if (s_batch_gen == s_ring_gen) {
        for (unsigned i = 0; i < s_batch.count; i++)
            if (s_batch.id[i] == id) { s_batch_row = i; return; }
    }
    /* Leave space for the ordinary uploads too, including b2, b3 and b5.
     * No wrap between reserving a chunk and binding any block of this draw. */
    if (vs > 256u || ps > 256u || s_ring_bytes - s_ring_at < sizeof s_batch.data + 8960u) return;
    xb_cb_stage(&s_batch, ((vs + 15u) & ~15u) * 16u, ((ps + 15u) & ~15u) * 16u);
    if (s_batch.count < 2) return;
    s_batch_first = ring_put(s_batch.data, s_batch.count * s_batch.stride);
    s_batch_gen = s_ring_gen;
    s_batch_row = 0;
}

static UINT batch_put(unsigned bank, const void *data, UINT bytes)
{
    if (s_batch_row < s_batch.count && bytes <= s_batch.size[bank]) {
        UINT offset = s_batch_row * s_batch.stride + bank * s_batch.size[0];
        if (!memcmp(s_batch.data + offset, data, bytes)) return s_batch_first + offset;
    }
    return ring_put(data, bytes);
}
