/* Whole buffers for zip_write.h: a deflate, the zlib stream a PNG holds, and the checksum. Apart from zip_write.c so that
 * a tool which only writes PNGs (frame_capture.c) links no archive code. */
#include <string.h>
#include <windows.h>
#include "zip_write.h"

typedef struct Memory {
    u8 *p;
    size_t n, cap;
} Memory;

static int to_memory(void *user, const u8 *data, size_t n)
{
    Memory *m = (Memory *)user;
    if (n > m->cap - m->n) return 0;
    memcpy(m->p + m->n, data, n);
    m->n += n;
    return 1;
}

size_t zip_deflate_bound(size_t src_len) { return src_len + (src_len >> 10) + 64; }

size_t zip_deflate_raw(const void *src, size_t src_len, void *dst, size_t dst_cap)
{
    Memory m = {(u8 *)dst, 0, dst_cap};
    ZipDeflate *d = zip_deflate_begin(to_memory, &m);
    if (!d) return 0;
    zip_deflate_feed(d, src, src_len);
    return zip_deflate_end(d) ? m.n : 0;
}

size_t zip_deflate_zlib(const void *src, size_t src_len, void *dst, size_t dst_cap)
{
    const u8 *p = (const u8 *)src;
    u8 *out = (u8 *)dst;
    u32 a = 1, b = 0;
    if (dst_cap < 8) return 0;
    size_t n = zip_deflate_raw(src, src_len, out + 2, dst_cap - 6);
    if (!n) return 0;
    out[0] = 0x78, out[1] = 0x9c;
    while (src_len) {
        size_t k = src_len > 5552 ? 5552 : src_len; /* the most sums of bytes that fit 32 bits */
        src_len -= k;
        while (k--) a += *p++, b += a;
        a %= 65521u, b %= 65521u;
    }
    out += n + 2;
    out[0] = (u8)(b >> 8), out[1] = (u8)b, out[2] = (u8)(a >> 8), out[3] = (u8)a;
    return n + 6;
}

/* Two threads may meet here first (the packer and a frame's PNG): each writes the same table. */
u32 zip_crc32(u32 crc, const void *data, size_t n)
{
    static u32 table[256];
    static volatile LONG ready;
    const u8 *p = (const u8 *)data;
    if (!ready) {
        for (u32 i = 0; i < 256; i++) {
            u32 v = i;
            for (int b = 0; b < 8; b++) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            table[i] = v;
        }
        InterlockedExchange(&ready, 1);
    }
    crc = ~crc;
    while (n--) crc = table[(crc ^ *p++) & 255u] ^ (crc >> 8);
    return ~crc;
}
