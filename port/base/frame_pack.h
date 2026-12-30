/* Lossless thumbnail keys and motion deltas. Nearest existing: save_state.c
 * uses Windows compression for much larger, infrequent snapshots.
 * LZ matches are in pixels, so repeated tiles and scan lines cost three
 * bytes each. The decoder only sees blocks produced in this process. */
#ifndef PORT_FRAME_PACK_H
#define PORT_FRAME_PACK_H
#include <string.h>
#include "frame_diag.h"

enum { RAW_BYTES = THUMB_PIXELS * sizeof(u32), HASH_SIZE = 8192 };
typedef char frame_pack_thumb_pixels_fit_u16[(THUMB_PIXELS < 65536) ? 1 : -1]; /* any C mode (Saturn builds without /std:c11) */

/* High bit: match of 3..130 pixels, followed by a little-endian distance.
 * Otherwise: 1..128 literal RGBA pixels. Raw size is its own format tag. */
static unsigned frame_pack(const u32 *src, u8 *out)
{
    u16 table[HASH_SIZE] = {0};
    unsigned p = 0, n = 0, run = 0;
    while (p < THUMB_PIXELS) {
        unsigned len = 0, from = 0;
        if (p + 2 < THUMB_PIXELS) {
            unsigned key = (src[p] * 0x9e3779b1u + src[p+1] * 0x85ebca77u) >> 19;
            from = table[key];
            table[key] = (u16)p;
            if (from < p && src[from] == src[p] && src[from+1] == src[p+1] && src[from+2] == src[p+2]) {
                unsigned limit = THUMB_PIXELS - p;
                if (limit > 130) limit = 130;
                len = 3;
                while (len < limit && src[from+len] == src[p+len]) ++len;
            }
        }
        if (len || run == 128) {
            if (run) {
                if (n + 1 + 4*run >= RAW_BYTES) goto raw;
                out[n++] = (u8)(run-1);
                memcpy(out+n, src+p-run, 4*run);
                n += 4*run;
                run = 0;
            }
        }
        if (len) {
            if (n + 3 >= RAW_BYTES) goto raw;
            out[n++] = (u8)(128 + len-3);
            out[n++] = (u8)(p-from);
            out[n++] = (u8)((p-from) >> 8);
            p += len;
        } else ++run, ++p;
    }
    if (run) {
        if (n + 1 + 4*run >= RAW_BYTES) goto raw;
        out[n++] = (u8)(run-1);
        memcpy(out+n, src+p-run, 4*run);
        n += 4*run;
    }
    return n;
raw:
    memcpy(out, src, RAW_BYTES);
    return RAW_BYTES;
}

static void frame_unpack(const u8 *src, unsigned size, u32 *out)
{
    if (size == RAW_BYTES) {
        memcpy(out, src, RAW_BYTES);
        return;
    }
    const u8 *end = src + size;
    while (src < end) {
        unsigned code = *src++;
        if (code < 128) {
            unsigned n = code + 1;
            memcpy(out, src, 4*n);
            src += 4*n;
            out += n;
        } else {
            unsigned n = code - 128 + 3, dist = src[0] + 256u*src[1];
            src += 2;
            if (dist >= n) memcpy(out, out-dist, 4*n);
            else {
                const u32 *from = out-dist;
                for (unsigned i = 0; i < n; ++i) out[i] = from[i];
            }
            out += n;
        }
    }
}
/* Between keys, runs come from the same position, a nearby position in
 * the previous image (camera scroll), or verbatim. Compare four pixels
 * at once. Stationary overlays can match even during a scroll. */
enum { KEY_INTERVAL = 48, GROUP_PIXELS = 4, RUN_SAME = 0, RUN_SHIFT = 1, RUN_LITERAL = 2 };
typedef char frame_groups_fit[(THUMB_PIXELS % GROUP_PIXELS == 0 && THUMB_PIXELS / GROUP_PIXELS < 16384) ? 1 : -1];

static int frame_motion(const u32 *src, const u32 *prev)
{
    int best = 0, score = 4;
    /* Probe only changed pixels. A poor estimate only costs literals. */
    int probes[64], n = 0;
    for (int i = 6 * THUMB_W; i < THUMB_PIXELS - 6 * THUMB_W && n < 64; i += 853)
        if (src[i] != prev[i]) probes[n++] = i;
    if (n < score) return 0;
    for (int y = -5; y <= 5; ++y) for (int x = -12; x <= 12; ++x) {
        int d = y * THUMB_W + x, matches = 0;
        for (int j = 0; j < n; ++j) matches += src[probes[j]] == prev[probes[j] + d];
        if (matches > score) score = matches, best = d;
        if (score == n) return best;
    }
    return best;
}

static unsigned frame_delta(const u32 *src, const u32 *prev, int shift, u8 *out)
{
    unsigned n = 0;
    int start = 0, kind = -1;
    for (int i = 0; i <= THUMB_PIXELS; i += GROUP_PIXELS) {
        int k = -1;
        if (i < THUMB_PIXELS) {
            if (!memcmp(src+i, prev+i, GROUP_PIXELS*4)) k = RUN_SAME;
            else if (shift && i+shift >= 0 && i+shift <= THUMB_PIXELS-GROUP_PIXELS &&
                     !memcmp(src+i, prev+(i+shift), GROUP_PIXELS*4)) k = RUN_SHIFT;
            else k = RUN_LITERAL;
        }
        if (k == kind) continue;
        if (i) {
            unsigned count = (unsigned)(i-start);
            u16 code = (u16)((kind << 14) | (count / GROUP_PIXELS));
            unsigned bytes = kind == RUN_LITERAL ? count * 4 : 0;
            if (n + 2 + bytes >= RAW_BYTES) return RAW_BYTES;
            memcpy(out+n, &code, 2);
            if (bytes) memcpy(out+n+2, src+start, bytes);
            n += 2 + bytes;
        }
        start = i, kind = k;
    }
    return n;
}

/* Apply in place. Preserve the reference only for displaced copies. */
static void frame_apply(const u8 *src, unsigned size, int shift, u32 *pixels, u32 *temp)
{
    const u8 *end = src + size;
    if (shift) memcpy(temp, pixels, RAW_BYTES);
    int i = 0;
    while (src < end) {
        u16 code;
        memcpy(&code, src, 2);
        src += 2;
        int count = (code & 16383) * GROUP_PIXELS;
        if ((code >> 14) == RUN_SHIFT) memcpy(pixels+i, temp+(i+shift), 4*count);
        else if ((code >> 14) == RUN_LITERAL) {
            memcpy(pixels+i, src, 4*count);
            src += 4*count;
        }
        i += count;
    }
}

typedef struct FrameCode { unsigned size, depth; int shift; } FrameCode;
typedef struct FrameBuffers {
    u32 last[THUMB_PIXELS], first[THUMB_PIXELS], temp[THUMB_PIXELS];
    u8 key[RAW_BYTES], delta[RAW_BYTES];
} FrameBuffers;

/* Skip spatial LZ on small deltas. Prefer a standalone key on ties. */
static FrameCode frame_encode(FrameBuffers *b, const u32 *pixels, unsigned depth)
{
    FrameCode c = {RAW_BYTES, 0, 0};
    if (depth && depth < KEY_INTERVAL) {
        c.depth = depth;
        if (!memcmp(pixels, b->last, RAW_BYTES)) { c.size = 0; return c; }
        c.shift = frame_motion(pixels, b->last);
        c.size = frame_delta(pixels, b->last, c.shift, b->delta);
        if (c.size <= 8192) return c;
    }
    unsigned key = frame_pack(pixels, b->key);
    if (key <= c.size) c = (FrameCode){key, 0, 0};
    return c;
}
#endif
