#include <windows.h>
#include <compressapi.h>
#include "np_internal.h"
#pragma comment(lib, "cabinet.lib")

/* Ordered chunks: frame at the start of simulation, raw bytes, wire
 * bytes, byte offset. Equal lengths denote an uncompressed checkpoint. */
enum { LIMIT = 64 << 20, HEADER = 17 };
int np_state_send(NpSession *s, int pi, uint32_t f)
{
    uint8_t *raw = NULL, *data, *compressed = NULL;
    uint32_t bytes = 0, size;
    COMPRESSOR_HANDLE codec;
    int ok;
    uint32_t epoch = s->peer[pi].epoch;
    U(s);
    ok = s->g.rollback.pack(s->g.ctx, &raw, &bytes) && raw && bytes && bytes <= LIMIT;
    data = raw;
    size = bytes;
    if (ok && CreateCompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, NULL, &codec)) {
        SIZE_T n;
        compressed = malloc(bytes);
        if (compressed && Compress(codec, raw, bytes, compressed, bytes, &n) && n < bytes)
            data = compressed, size = (uint32_t)n;
        CloseCompressor(codec);
    }
    L(s);
    ok = ok && s->peer[pi].epoch == epoch && s->peer[pi].up;
    for (uint32_t at = 0; ok && at < size; at += PIECE) {
        uint8_t m[HEADER + PIECE] = {M_RESYNC_STATE};
        uint32_t n = size - at < PIECE ? size - at : PIECE;
        w32(m+1, f), w32(m+5, bytes), w32(m+9, size), w32(m+13, at);
        memcpy(m+HEADER, data+at, n);
        ok = s->t.send(s->t.self, pi, 1, m, HEADER + (int)n) == 0;
    }
    free(raw);
    free(compressed);
    if (ok && f > 1) s->resyncs++;
    return ok;
}

void np_state_recv(NpSession *s, const uint8_t *m, int len)
{
    if (len <= HEADER) return;
    uint32_t f = r32(m+1), raw = r32(m+5), size = r32(m+9), at = r32(m+13);
    uint32_t n = (uint32_t)len - HEADER;
    if (!f || !size || size > raw || raw > LIMIT || at > size || n > size - at) return;
    if (!at) {
        free(s->state);
        s->state = malloc(size);
        s->state_tick = f, s->state_raw = raw, s->state_len = size, s->state_got = 0;
    }
    if (!s->state || s->state_tick != f || s->state_len != size || s->state_raw != raw || s->state_got != at) return;
    memcpy(s->state + at, m + HEADER, n);
    s->state_got += n;
}

int np_state_load(NpSession *s, uint32_t f)
{
    uint8_t *wire = s->state, *data = wire;
    uint32_t size = s->state_len, raw = s->state_raw;
    int ok = wire && s->state_got == size && f == s->state_tick;
    s->state = NULL;
    U(s);
    if (ok && size != raw) {
        DECOMPRESSOR_HANDLE codec = NULL;
        SIZE_T made;
        data = malloc(raw);
        ok = data && CreateDecompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, NULL, &codec);
        if (ok) {
            ok = Decompress(codec, wire, size, data, raw, &made) && made == raw;
            CloseDecompressor(codec);
        }
    }
    if (ok) ok = s->g.rollback.unpack(s->g.ctx, data, raw);
    if (data != wire) free(data);
    free(wire);
    L(s);
    if (!ok) s->end = NP_END_STATE;
    else if (f > 1) s->resyncs++;
    return ok;
}
