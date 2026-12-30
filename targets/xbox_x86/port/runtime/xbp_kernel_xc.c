/* The kernel's Xc* crypto exports the titles reach: SHA-1 (XcSHAInit/Update/Final) and HMAC-SHA1 (XcHMAC). XAPI's save
 * signatures (XCalculateSignature*) hash through these, so they give the real digests. The SHA context is the title's
 * own buffer (XC_SERVICE_SHA_CONTEXT_SIZE, 116 bytes): five state words, the byte count (64-bit), 64 bytes pending.
 *
 * Nearest existing: none in the kits; FIPS 180-4's SHA-1 and RFC 2104's HMAC, written here. */
#include "save_trace.h"
#include <intrin.h>
#include <string.h>
#include "xbp.h"
#include "base.h"

typedef struct Sha {
    u32 h[5];
    u64 n;
    u8 buf[64];
} Sha;

static u32 rol(u32 x, u32 k) { return x << k | x >> (32u - k); }

/* SHA-NI uses four rounds per instruction, with A and the earliest message word in the high lanes. */
static int use_sha;
static void blocks_sha(Sha *s, const u8 *p, u32 bytes)
{
    const __m128i reverse = _mm_set_epi8(0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15);
    __m128i abcd = _mm_shuffle_epi32(_mm_loadu_si128((const __m128i *)s->h), 0x1b);
    __m128i e = _mm_set_epi32((int)s->h[4], 0, 0, 0);
    for (; bytes; bytes -= 64, p += 64) {
        __m128i start = abcd, last = e, m[4];
        for (int i = 0; i < 4; i++) m[i] = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(p + 16 * i)), reverse);
        /* Each group consumes four words and prepares the same slot for use 16 rounds later.
         * Keep indices and the round selector constant so the schedule stays in registers. */
#define ROUNDS(i, k) { \
    __m128i in = (i) ? _mm_sha1nexte_epu32(last, m[(i) & 3]) : _mm_add_epi32(e, m[0]); \
    last = abcd; \
    abcd = _mm_sha1rnds4_epu32(abcd, in, k); \
}
#define NEXT(i, k) ROUNDS(i, k) { \
    __m128i t = _mm_sha1msg1_epu32(m[(i) & 3], m[((i) + 1) & 3]); \
    m[(i) & 3] = _mm_sha1msg2_epu32(_mm_xor_si128(t, m[((i) + 2) & 3]), m[((i) + 3) & 3]); \
}
        NEXT(0, 0)  NEXT(1, 0)    NEXT(2, 0)    NEXT(3, 0)    NEXT(4, 0)
        NEXT(5, 1)  NEXT(6, 1)    NEXT(7, 1)    NEXT(8, 1)    NEXT(9, 1)
        NEXT(10, 2) NEXT(11, 2)   NEXT(12, 2)   NEXT(13, 2)   NEXT(14, 2)
        NEXT(15, 3) ROUNDS(16, 3) ROUNDS(17, 3) ROUNDS(18, 3) ROUNDS(19, 3)
#undef NEXT
#undef ROUNDS
        abcd = _mm_add_epi32(abcd, start);
        e = _mm_sha1nexte_epu32(last, e);
    }
    _mm_storeu_si128((__m128i *)s->h, _mm_shuffle_epi32(abcd, 0x1b));
    s->h[4] = (u32)_mm_cvtsi128_si32(_mm_srli_si128(e, 12));
}

static void block(Sha *s, const u8 *p)
{
    u32 w[16], a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];
    for (u32 i = 0; i < 16u; i++) {
        memcpy(&w[i], p + 4 * i, 4);
        w[i] = _byteswap_ulong(w[i]);
    }
    /* A 16-word rolling schedule lets each group prepare its words alongside the rounds. */
#define SLOT(i) w[(i) & 15]
#define STEP(i, f, k) { \
    u32 x = (i) < 16 ? SLOT(i) : rol(SLOT((i) - 3) ^ SLOT((i) - 8) ^ SLOT((i) - 14) ^ SLOT(i), 1); \
    u32 t = rol(a, 5) + (f) + e + (k) + x; \
    SLOT(i) = x; e = d; d = c; c = rol(b, 30); b = a; a = t; \
}
#define FOUR(i, f, k) STEP(i, f, k) STEP(i + 1, f, k) STEP(i + 2, f, k) STEP(i + 3, f, k)
#define STAGE(i, f, k) FOUR(i, f, k) FOUR(i + 4, f, k) FOUR(i + 8, f, k) FOUR(i + 12, f, k) FOUR(i + 16, f, k)
    STAGE(0, d ^ (b & (c ^ d)), 0x5A827999u)
    STAGE(20, b ^ c ^ d, 0x6ED9EBA1u)
    STAGE(40, (b & c) | (d & (b | c)), 0x8F1BBCDCu)
    STAGE(60, b ^ c ^ d, 0xCA62C1D6u)
#undef STAGE
#undef FOUR
#undef STEP
#undef SLOT
    s->h[0] += a, s->h[1] += b, s->h[2] += c, s->h[3] += d, s->h[4] += e;
}

static void sha_init(Sha *s)
{
    static const u32 h0[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    memset(s, 0, sizeof *s);
    memcpy(s->h, h0, sizeof h0);
}

static void sha_update(Sha *s, const u8 *p, u32 n)
{
    while (n) {
        u32 at = (u32)(s->n & 63u), take = 64u - at < n ? 64u - at : n;
        if (!at && n >= 64u) {
            u32 bytes = n & ~63u;
            if (use_sha) blocks_sha(s, p, bytes);
            else for (u32 i = 0; i < bytes; i += 64u) block(s, p + i);
            s->n += bytes, p += bytes, n -= bytes;
            memcpy(s->buf, p - 64, 64); /* preserve the last block in the guest-visible context */
            continue;
        }
        memcpy(s->buf + at, p, take);
        s->n += take, p += take, n -= take;
        if (at + take == 64u) {
            if (use_sha) blocks_sha(s, s->buf, 64);
            else block(s, s->buf);
        }
    }
}

static void sha_final(Sha *s, u8 out[20])
{
    u64 bits = s->n * 8u;
    u8 pad[72] = {0x80}, len[8];
    u32 at = (u32)(s->n & 63u), np = at < 56u ? 56u - at : 120u - at;
    for (u32 i = 0; i < 8u; i++) len[i] = (u8)(bits >> (56u - 8u * i));
    sha_update(s, pad, np);
    sha_update(s, len, 8);
    for (u32 i = 0; i < 20u; i++) out[i] = (u8)(s->h[i / 4u] >> (24u - 8u * (i % 4u)));
}

/* the guest context <-> Sha (fixed little-endian layout: h[5], n, buf) */
static void load(u32 g, Sha *s)
{
    for (u32 i = 0; i < 5u; i++) s->h[i] = rd32(g + 4u * i);
    s->n = (u64)rd32(g + 20u) | (u64)rd32(g + 24u) << 32;
    for (u32 i = 0; i < 64u; i++) s->buf[i] = (u8)rd8(g + 28u + i);
}

static void store(u32 g, const Sha *s)
{
    for (u32 i = 0; i < 5u; i++) wr32(g + 4u * i, s->h[i]);
    wr32(g + 20u, (u32)s->n), wr32(g + 24u, (u32)(s->n >> 32));
    for (u32 i = 0; i < 64u; i++) wr8(g + 28u + i, s->buf[i]);
}

static void update_guest(Sha *s, u32 at, u32 n)
{
    u8 tmp[512];
    while (n) {
        /* Try a bulk view, then a single page for splits across aliases or memory regions.
         * Keep live kernel data (KeTickCount), devices, faults and wrap on rd8's path. */
        const u32 data = XBP_KBLK + XBP_K_DATA, end = XBP_KBLK + XBP_K_TLS;
        u32 k = n < 65536u ? n : 65536u, page = 4096u - (at & 4095u);
        if (at < data && k > data - at) k = data - at;
        const u8 *p = at >= data && at < end ? NULL : xbp_ram(at, k);
        if (!p && k > page) {
            k = page;
            if (at < data || at >= end) p = xbp_ram(at, k);
        }
        if (!p) {
            if (k > sizeof tmp) k = sizeof tmp;
            for (u32 i = 0; i < k; i++) tmp[i] = (u8)rd8(at + i);
            p = tmp;
        }
        sha_update(s, p, k);
        at += k, n -= k;
    }
}

static u32 k_sha_init(XbCpu *c) /* XcSHAInit(ctx) */
{
    Sha s;
    sha_init(&s);
    store(KARG(0), &s);
    return 0;
}

static u32 k_sha_update(XbCpu *c) /* XcSHAUpdate(ctx, input, length) */
{
    Sha s;
    load(KARG(0), &s);
    update_guest(&s, KARG(1), KARG(2));
    store(KARG(0), &s);
    return 0;
}

static u32 k_sha_final(XbCpu *c) /* XcSHAFinal(ctx, digest[20]) */
{
    Sha s;
    u8 d[20];
    load(KARG(0), &s);
    sha_final(&s, d);
    store(KARG(0), &s);
    for (u32 i = 0; i < 20u; i++) wr8(KARG(1) + i, d[i]);
    return 0;
}

/* XcHMAC(key, key_len, data, data_len, data2, data2_len, digest[20]): HMAC-SHA1 over data then data2; the kernel uses
 * at most 64 key bytes */
static u32 k_hmac(XbCpu *c)
{
    u8 k[64] = {0}, pad[64], inner[20], d[20];
    u32 kn = KARG(1) < 64u ? KARG(1) : 64u;
    Sha s;
    for (u32 i = 0; i < kn; i++) k[i] = (u8)rd8(KARG(0) + i);
    for (u32 i = 0; i < 64u; i++) pad[i] = k[i] ^ 0x36u;
    sha_init(&s);
    sha_update(&s, pad, 64);
    SAVE_TRACE("xbox", "hmac", "", 0, KARG(2), 0, KARG(3),
        "\"guest_buf2\":%u,\"size2\":%u,\"digest_buf\":%u", KARG(4), KARG(5), KARG(6));
    if (KARG(2)) update_guest(&s, KARG(2), KARG(3));
    if (KARG(4)) update_guest(&s, KARG(4), KARG(5));
    sha_final(&s, inner);
    for (u32 i = 0; i < 64u; i++) pad[i] = k[i] ^ 0x5Cu;
    sha_init(&s);
    sha_update(&s, pad, 64);
    sha_update(&s, inner, 20);
    sha_final(&s, d);
    for (u32 i = 0; i < 20u; i++) wr8(KARG(6) + i, d[i]);
    return 0;
}

void xbp_kxc_register(void)
{
    int cpu[4];
    __cpuid(cpu, 0);
    if (cpu[0] >= 7) {
        __cpuid(cpu, 1);
        int ssse3 = cpu[2] & (1 << 9);
        __cpuidex(cpu, 7, 0);
        use_sha = ssse3 && (cpu[1] & (1 << 29));
    }
    xbp_k_set(335, k_sha_init), xbp_k_set(336, k_sha_update), xbp_k_set(337, k_sha_final), xbp_k_set(340, k_hmac);
}
