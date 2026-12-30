/* Shared by the translated store path and gc_gx_fifo.c. Only append inside
 * a known linked command. The decoder owns headers and crossing stores. */
#ifndef GC_WGP_H
#define GC_WGP_H
#include <intrin.h>
#include <string.h>
#include "gc.h"

#define GC_PIPE_CAP 0x40000u
typedef struct GcWgp {
    u32 len, wait_for;
    int linked;
    u8 data[GC_PIPE_CAP];
} GcWgp;
extern GcWgp gc_wgp;
extern volatile long long gc_mmio_writes;
extern u32 gc_mem_watch_word;
extern int gx_submit_batch_enabled;

static __forceinline void gc_wgp_append(u32 v, u32 size)
{
    u32 at = gc_wgp.len;
    if (size == 4) {
        u32 word = _byteswap_ulong(v);
        memcpy(gc_wgp.data + at, &word, sizeof word);
    } else if (size == 2) {
        u16 half = _byteswap_ushort((u16)v);
        memcpy(gc_wgp.data + at, &half, sizeof half);
    } else gc_wgp.data[at] = (u8)v;
    gc_wgp.len = at + size;
}

static __forceinline int gc_wgp_payload(u32 v, u32 size)
{
    u32 at = gc_wgp.len;
    if (size > 4u || at + size >= gc_wgp.wait_for || at > GC_PIPE_CAP - 4u) return 0;
    gc_wgp_append(v, size);
    return 1;
}

/* The bytes to wait for after an opcode: a register command's length, or an XF load's or a draw's header. 0: any other */
static __forceinline u32 gc_wgp_first(u32 op)
{
    return op == 0x61u ? 5u : op == 0x08u ? 6u : op == 0x10u || op >= 0x80u ? 3u : 0u;
}

/* The opcode of a command, as a store by itself with nothing held */
static __forceinline int gc_wgp_open(u32 op)
{
    if (gc_wgp.len || !gc_wgp.linked || !gx_submit_batch_enabled) return 0;
    gc_wgp.data[0] = (u8)op;
    gc_wgp.len = 1;
    gc_wgp.wait_for = gc_wgp_first(op);
    return 1;
}

/* A staged run of stores, already in guest byte order. The recorder consumes
 * at most one line here. Keep watched writes and all decoder work scalar. */
#define GC_WGP_GATHER_RUN 1
void gc_wgp_gather_bytes(const u8 *bytes, u32 size);
static __forceinline int gc_wgp_record(const u8 *bytes, u32 size, u32 stores)
{
    if (gc_wgp.linked || gc_wgp.wait_for || gc_mem_watch_word == 0x0C008000u ||
        !size || size > 32u) return 0;
    gc_mmio_writes += stores;
    gc_wgp_gather_bytes(bytes, size);
    return 1;
}

/* Inputs are staged, contiguous words (possibly unaligned). Only a linked
 * decoder sets wait_for. A link change clears it. Leave any store reaching
 * the boundary to wr32 so it observes watches, gathers and drains as usual. */
static __forceinline u8 *gc_wgp_reserve_words(u32 count)
{
    u32 at = gc_wgp.len;
    if (!count || count > GC_PIPE_CAP / 4u || at > GC_PIPE_CAP - count * 4u ||
        at + count * 4u >= gc_wgp.wait_for || gc_mem_watch_word == 0x0C008000u) return NULL;
    /* Draw payloads start at byte 3. A partially received CP or XF
     * header can already have a known command length. */
    if (at < 5u && (at < 3u || gc_wgp.data[0] < 0x80u)) return NULL;
    gc_wgp.len = at + count * 4u;
    gc_mmio_writes += count;
    return gc_wgp.data + at;
}

/* Already in guest byte order, e.g. contiguous words read from MEM1. */
static __forceinline void gc_wgp_write_be32_burst(const void *words, u32 count)
{
    const u8 *src = (const u8 *)words;
    u8 *dst = gc_wgp_reserve_words(count);
    if (dst) {
        memcpy(dst, src, (size_t)count * 4u);
        return;
    }
    for (u32 i = 0; i < count; ++i, src += 4) {
        u32 word;
        memcpy(&word, src, 4);
        wr32(0xCC008000u, _byteswap_ulong(word));
    }
}

/* Host-order singles or raw stfs bits. Never convert float payloads. */
static __forceinline void gc_wgp_write_f32_burst(const void *words, u32 count)
{
    const u8 *src = (const u8 *)words;
    u8 *dst = gc_wgp_reserve_words(count);
    for (u32 i = 0; i < count; ++i, src += 4) {
        u32 word;
        memcpy(&word, src, 4);
        if (!dst) wr32(0xCC008000u, word);
        else {
            word = _byteswap_ulong(word);
            memcpy(dst + i * 4u, &word, 4);
        }
    }
}
#endif
