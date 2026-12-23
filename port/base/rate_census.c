/* The rate census recorder: which guest words change between samples taken at fixed times on the console's clock
 * (rate_census.h has the options). Nothing runs unless --rate-census is given.
 *
 * File (little-endian): "RCS1", u32 version 1, u32 regions, then per region u32 guest, u32 size; one baseline record
 * "BASE" u32 frame, f64 clock_ms, u64 hash of all regions; then per sample "SMPL" u32 frame, f64 clock_ms, u32 n and n
 * records: u32 address (bit 0 set: the word's first change, its value at the baseline follows as u32), u32 new value.
 * Only changed words are written, never whole memory; a word's value at any sample is its baseline value (from its
 * first record) followed by its changes. The file stops growing at --rate-census-max (logged; the sample is cut).
 *
 * A shadow copy of the regions is compared page by page (a memcmp per 4 KB, then words), so the cost is one pass over
 * guest memory per sample (about 20 ms for 128 MB) and nothing per tick. Kit write-watch users (texture caches, rewind)
 * are not disturbed: no write-watch reset is taken.
 *
 * Nearest existing: port/base/pace_rec.c - a CSV row per tick for up to 8 named words and the camera; it can't find
 * words nobody has named. ram_frames.c (Dreamcast) writes changed 32-byte blocks per frame of one console's RAM, with no
 * clock alignment and far more output. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "base.h"
#include "rate_census.h"

#define RC_REGIONS 4u
#define RC_PAGE 4096u

typedef struct RcRegion {
    u32 guest, size;
    u8 *host;
    u8 *shadow;
    u32 *seen; /* one bit per word: written once already */
} RcRegion;

int rate_census_on;
static RcRegion s_r[RC_REGIONS];
static u32 s_nr;
static char s_path[520];
static double s_every = 500.0, s_for = 30000.0, s_next, s_base_clock;
static u32 s_from, s_samples, s_words_total;
static u64 s_cap = 45ull << 20, s_bytes;
static FILE *s_f;
static int s_based, s_done;
static u32 *s_buf;
static size_t s_buf_n, s_buf_cap;

int rate_census_option(const char *arg, const char *value)
{
    if (strncmp(arg, "--rate-census", 13) != 0) return word_watch_option(arg, value);
    if (!value) return 0;
    if (!strcmp(arg, "--rate-census")) {
        snprintf(s_path, sizeof s_path, "%s", value);
        rate_census_on = s_path[0] != 0;
    } else if (!strcmp(arg, "--rate-census-from")) s_from = (u32)strtoul(value, NULL, 0);
    else if (!strcmp(arg, "--rate-census-every")) s_every = atof(value);
    else if (!strcmp(arg, "--rate-census-for")) s_for = atof(value);
    else if (!strcmp(arg, "--rate-census-max")) s_cap = (u64)strtoull(value, NULL, 0) << 20;
    else return 0;
    if (s_every < 1.0) s_every = 1.0;
    return 2;
}

void rate_census_memory(u32 guest, u8 *host, u32 size)
{
    if (s_nr >= RC_REGIONS || !host || !size) return;
    s_r[s_nr].guest = guest, s_r[s_nr].host = host, s_r[s_nr].size = size & ~(RC_PAGE - 1u);
    s_nr++;
}

int rate_census_has_memory(void) { return s_nr != 0; }

static void put(const void *p, size_t n)
{
    if (s_f && fwrite(p, 1, n, s_f) == n) s_bytes += n;
}

static void put32(u32 v) { put(&v, 4); }

static void buf_add(u32 v)
{
    if (s_buf_n == s_buf_cap) {
        size_t cap = s_buf_cap ? s_buf_cap * 2u : 65536u;
        u32 *b = (u32 *)realloc(s_buf, cap * sizeof *b);
        if (!b) return;
        s_buf = b, s_buf_cap = cap;
    }
    s_buf[s_buf_n++] = v;
}

static void stop(const char *why)
{
    if (s_done) return;
    s_done = 1;
    if (s_f) fclose(s_f), s_f = NULL;
    port_log("rate census: stopped (%s): %u samples, %u word changes, %llu bytes in %s\n", why, s_samples, s_words_total,
             (unsigned long long)s_bytes, s_path);
    for (u32 i = 0; i < s_nr; i++) {
        free(s_r[i].shadow), free(s_r[i].seen);
        s_r[i].shadow = NULL, s_r[i].seen = NULL;
    }
    free(s_buf), s_buf = NULL, s_buf_n = s_buf_cap = 0;
}

static u64 hash_regions(void)
{
    u64 h = 0xcbf29ce484222325ull;
    for (u32 i = 0; i < s_nr; i++) {
        const u64 *w = (const u64 *)s_r[i].host;
        for (size_t k = 0, n = s_r[i].size / 8u; k < n; k++) h = (h ^ w[k]) * 0x100000001b3ull;
    }
    return h;
}

static void baseline(u32 frame, double clock_ms)
{
    u64 hash;
    if (fopen_s(&s_f, s_path, "wb") || !s_f) {
        s_f = NULL;
        port_log("rate census: cannot write %s\n", s_path);
        s_done = 1;
        return;
    }
    for (u32 i = 0; i < s_nr; i++) {
        s_r[i].shadow = (u8 *)malloc(s_r[i].size);
        s_r[i].seen = (u32 *)calloc(s_r[i].size / 128u + 1u, 4);
        if (!s_r[i].shadow || !s_r[i].seen) {
            stop("no memory for the shadow copy");
            return;
        }
        memcpy(s_r[i].shadow, s_r[i].host, s_r[i].size);
    }
    hash = hash_regions();
    put("RCS1", 4), put32(1u), put32(s_nr);
    for (u32 i = 0; i < s_nr; i++) put32(s_r[i].guest), put32(s_r[i].size);
    put("BASE", 4), put32(frame), put(&clock_ms, 8), put(&hash, 8);
    fflush(s_f);
    s_based = 1, s_base_clock = clock_ms, s_next = clock_ms + s_every;
    port_log("rate census: baseline at frame %u clock %.3f ms, memory hash %016llx (%u region%s), sampling every %.0f ms for %.0f ms\n",
             frame, clock_ms, (unsigned long long)hash, s_nr, s_nr == 1 ? "" : "s", s_every, s_for);
}

static void sample(u32 frame, double clock_ms)
{
    u32 n;
    s_buf_n = 0;
    for (u32 i = 0; i < s_nr; i++) {
        RcRegion *r = &s_r[i];
        for (u32 p = 0; p < r->size; p += RC_PAGE) {
            if (!memcmp(r->host + p, r->shadow + p, RC_PAGE)) continue;
            const u32 *now = (const u32 *)(r->host + p);
            u32 *was = (u32 *)(r->shadow + p);
            for (u32 k = 0; k < RC_PAGE / 4u; k++) {
                u32 v = now[k], w = (p >> 2) + k;
                if (v == was[k]) continue;
                if (!(r->seen[w >> 5] & (1u << (w & 31u)))) {
                    r->seen[w >> 5] |= 1u << (w & 31u);
                    buf_add((r->guest + p + k * 4u) | 1u), buf_add(was[k]);
                } else buf_add(r->guest + p + k * 4u);
                buf_add(v);
                was[k] = v;
            }
        }
    }
    n = (u32)s_buf_n;
    u32 words = 0;
    for (size_t k = 0; k < s_buf_n; k += (s_buf[k] & 1u) ? 3u : 2u) words++;
    put("SMPL", 4), put32(frame), put(&clock_ms, 8), put32(n);
    if (s_bytes + (u64)n * 4u > s_cap) {
        /* cut the sample at a record boundary that fits */
        size_t keep = 0, room = (size_t)((s_cap > s_bytes ? s_cap - s_bytes : 0) / 4u);
        while (keep < s_buf_n) {
            size_t len = (s_buf[keep] & 1u) ? 3u : 2u;
            if (keep + len > room) break;
            keep += len;
        }
        _fseeki64(s_f, -4, SEEK_CUR), s_bytes -= 4, put32((u32)keep);
        put(s_buf, keep * 4u);
        s_samples++, s_words_total += words;
        stop("file size limit reached");
        return;
    }
    put(s_buf, (size_t)n * 4u);
    fflush(s_f);
    s_samples++, s_words_total += words;
    port_log("rate census: sample %u at frame %u clock %.3f ms: %u words changed (%llu bytes so far)\n", s_samples, frame,
             clock_ms, words, (unsigned long long)s_bytes);
}

void rate_census_tick(u32 frame, double clock_ms)
{
    if (!rate_census_on || s_done || !s_nr) return;
    if (!s_based) {
        if (frame >= s_from) baseline(frame, clock_ms);
        return;
    }
    if (clock_ms + 1.0 < s_next) return; /* one ms: the clock rounds a 60 Hz tick to whole ms steps */
    sample(frame, clock_ms);
    while (s_next <= clock_ms + 1.0) s_next += s_every;
    if (!s_done && clock_ms - s_base_clock + 0.25 >= s_for) stop("its time span is done");
}
