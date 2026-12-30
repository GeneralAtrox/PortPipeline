/* Guest memory for the port form: tc_rt.h's rd and wr over MEM1 (cached 0x80000000, uncached 0xc0000000, physical), the
 * locked cache at 0xe0000000 and Flipper's registers at 0xcc000000 (gc_hw.c). Anything else stops the run with a fault.
 * The judge-only calls (the exit frame, a save helper's entry registers) do nothing here.
 *
 * Nearest existing: targets/gamecube_ppc/runtime/tc_rt.c (the judge's memory: MEM1 only, hardware reads fault, every
 * store logged); this one answers the hardware and keeps no log. */
#include "gc_rewind_internal.h"
#include <windows.h>
#include <intrin.h>
#include <stdlib.h>
#include <string.h>
#include "gc_wgp.h"
#include "base.h"
#pragma intrinsic(_byteswap_ushort, _byteswap_ulong, _byteswap_uint64)

u8 *gc_mem1, *gc_aram;
static u8 s_lc[GC_LC_SIZE];
static volatile LONG64 s_mmio_reads;
volatile long long gc_mmio_writes;
u32 gc_mem_watch_word = 1u; /* GC_WATCH=ADDR (hex): log stores to that word with the call stack */
static u32 s_watch_hits, s_watch_from; /* GC_WATCH_FROM=FRAME: from that frame */

static void watch(u32 a, u32 v)
{
    if (gc_frame_number() >= s_watch_from && s_watch_hits++ < 64) {
        port_log("watch: %08x <- %08x (gc_sp %08x)\n", a, v, gc_sp);
        gc_trace_dump();
    }
}
#define WATCH(a, v) if (((a) & 0x3FFFFFFCu) == gc_mem_watch_word) watch(a, v) /* any mirror */
/* A store into MEM1: its pages changed. Under a kept EFB copy it is the game's own bytes, which the copy's write-back
 * must keep. An unaligned store can end in the next page. */
static __forceinline void stored(u32 o, u32 n)
{
    gc_dirty_pages[o >> GC_PAGE_BITS] = 1;
    if ((o & 4095u) + n > 4096u) {
        gc_dirty_pages[(o + n - 1u) >> GC_PAGE_BITS] = 1;
    } else {
        if (!gc_efb_pages[o >> GC_PAGE_BITS]) return;
        /* A previous store has claimed this entire tile for every live
         * copy. A new copy or state restore advances the generation. */
        const GcDirtyGroup *g = &gc_efb_marked[o >> 10];
        if ((o & 31u) + n <= 32u && g->gen == gc_efb_gen &&
            (g->tiles & (1u << ((o >> 5) & 31u)))) return;
    }
    gx_tex_efb_dirty(o, n);
}
static __forceinline void stored_at(const u8 *p, u32 n)
{
    uintptr_t o = (uintptr_t)p - (uintptr_t)gc_mem1;
    if (o < GC_MEM1_SIZE) stored((u32)o, n);
}

/* A device's write straight into memory (DVD, ARAM, AX, EXI, the FIFO, an EFB copy) that covers the watched word */
void gc_mem_dma(u32 a, u32 n, const char *who)
{
    const u8 *d = gc_ram(a, n); /* marks every page of the range */
    u32 o = a & 0x3FFFFFFFu;
    if (d && n) gx_tex_efb_dirty((u32)(d - gc_mem1), n);
    if (gc_mem_watch_word != 1u && gc_mem_watch_word - o < n && gc_frame_number() >= s_watch_from && s_watch_hits++ < 64) {
        const u8 *p = gc_ram_read(gc_mem_watch_word, 4);
        port_log("watch: %s %08x+%x -> %08x now %08x (frame %u)\n", who, a, n, gc_mem_watch_word,
                 p ? _byteswap_ulong(*(const u32 *)p) : 0u, gc_frame_number());
        gc_trace_dump();
    }
}

static u8 *guest_pages(size_t size)
{
    const DWORD flags = MEM_RESERVE | MEM_COMMIT;
    u8 *p = VirtualAlloc(NULL, size, flags | MEM_WRITE_WATCH, PAGE_READWRITE);
    if (!p) p = VirtualAlloc(NULL, size, flags, PAGE_READWRITE);
    return p;
}

int gc_mem_init(void)
{
    gc_mem1 = guest_pages(GC_MEM1_SIZE);
    gc_aram = guest_pages(GC_ARAM_SIZE);
    {
        char *w = NULL;
        if (!_dupenv_s(&w, NULL, "GC_WATCH") && w) {
            gc_mem_watch_word = (u32)strtoul(w, NULL, 16) & 0x3FFFFFFCu;
            free(w);
        }
        char from[16];
        if (GetEnvironmentVariableA("GC_WATCH_FROM", from, sizeof from)) s_watch_from = (u32)atoi(from);
    }
    gc_pages_trace(0, GC_PAGES);
    return gc_mem1 && gc_aram;
}

static u8 *ram(u32 a, u32 n)
{
    if (gc_rel_virtual(a) && gc_rel_section_count) a = gc_rel_addr(a);
    /* 0x80.. cached, 0xc0.. uncached, 0x00.. physical (what the DMA registers hold): the same bytes */
    u32 o = a >= 0xC0000000u ? a - 0xC0000000u : a >= 0x80000000u ? a - 0x80000000u : a;
    if (o < GC_MEM1_SIZE && n <= GC_MEM1_SIZE - o) return gc_mem1 + o;
    return NULL;
}

const u8 *gc_ram_read(u32 a, u32 n) { return ram(a, n); }

u8 *gc_ram(u32 a, u32 n)
{
    u8 *p = ram(a, n);
    if (p) gc_pages_mark((u32)(p - gc_mem1), n);
    return p;
}

static __forceinline u8 *at(u32 a, u32 n)
{
    /* Cached and uncached MEM1 differ only in bit 30. All callers use a fixed width. */
    u32 o = (a & ~0x40000000u) - 0x80000000u;
    if (o <= GC_MEM1_SIZE - n) return gc_mem1 + o;
    o = a - 0xE0000000u;
    if (o <= GC_LC_SIZE - n) return s_lc + o;
    if (gc_rel_virtual(a) && gc_rel_section_count) return ram(a, n); /* a store marks its page itself */
    return NULL;
}

static int mmio(u32 a) { return a - 0xCC000000u < 0x10000u; }

static LONG64 s_efb_peeks, s_efb_pokes, s_low_reads;
static u32 s_low_first;

static u32 io_read(u32 a, int size)
{
    if (a - 0xC8000000u < 0x01000000u) { /* GXPeekARGB / GXPeekZ */
        InterlockedIncrement64(&s_efb_peeks);
        return gc_gx_efb_peek(a);
    }
    if (a < GC_MEM1_SIZE - 4u) { /* MEM1 by its physical address, as Dolphin reads it without the MMU: a game that
                                  * reads through a stale or null pointer (an argument slot its caller never wrote)
                                  * reads low memory instead of stopping; counted, and the first logged */
        const u8 *m = gc_mem1 + a;
        if (InterlockedIncrement64(&s_low_reads) == 1) s_low_first = a;
        return size == 1 ? m[0] : size == 2 ? (u32)m[0] << 8 | m[1] : (u32)m[0] << 24 | (u32)m[1] << 16 | (u32)m[2] << 8 | m[3];
    }
    if (!mmio(a)) gc_stop("fault", "read outside guest memory", a);
    InterlockedIncrement64(&s_mmio_reads);
    return gc_mmio_read(a & 0xFFFFu, size);
}

static void io_write(u32 a, u32 v, int size)
{
    if (a - 0xC8000000u < 0x01000000u) { /* GXPokeARGB / GXPokeZ: not drawn yet, counted */
        InterlockedIncrement64(&s_efb_pokes);
        return;
    }
    if (!mmio(a)) gc_stop("fault", "write outside guest memory", a);
    ++gc_mmio_writes;
    gc_mmio_write(a & 0xFFFFu, v, size);
}

/* Keep the common MEM1 loads as leaf functions. The locked cache, relocated
 * addresses and devices still use the same checked slow path. */
static __declspec(noinline) u32 read_other(u32 a, int size)
{
    const u8 *p = at(a, (u32)size);
    if (!p) return io_read(a, size);
    if (size == 4) return _byteswap_ulong(*(const u32 *)p);
    if (size == 2) return _byteswap_ushort(*(const u16 *)p);
    return *p;
}

u8 rd8(u32 a)
{
    u32 o = (a & ~0x40000000u) - 0x80000000u;
    return o < GC_MEM1_SIZE ? gc_mem1[o] : (u8)read_other(a, 1);
}

u16 rd16(u32 a)
{
    u32 o = (a & ~0x40000000u) - 0x80000000u;
    return o <= GC_MEM1_SIZE - 2u ? _byteswap_ushort(*(u16 *)(gc_mem1 + o)) : (u16)read_other(a, 2);
}

static __forceinline u32 load_word(u32 a)
{
    u32 o = (a & ~0x40000000u) - 0x80000000u;
    return o <= GC_MEM1_SIZE - 4u ? _byteswap_ulong(*(u32 *)(gc_mem1 + o)) : read_other(a, 4);
}

u32 rd32(u32 a) { return load_word(a); }

u64 rd64(u32 a)
{
    u8 *p = at(a, 8);
    if (p) return _byteswap_uint64(*(u64 *)p);
    return ((u64)io_read(a, 4) << 32) | io_read(a + 4u, 4);
}

f32 rdf32(u32 a)
{
    union { u32 w; f32 f; } v;
    v.w = load_word(a);
    return v.f;
}

f64 rdf64(u32 a)
{
    union { u64 w; f64 f; } v;
    v.w = rd64(a);
    return v.f;
}

static __declspec(noinline) void write_other(u32 a, u32 v, int size)
{
    WATCH(a, v);
    u8 *p = at(a, (u32)size);
    if (!p) {
        io_write(a, v, size);
        return;
    }
    if (size == 4) *(u32 *)p = _byteswap_ulong(v);
    else if (size == 2) *(u16 *)p = _byteswap_ushort((u16)v);
    else *p = (u8)v;
    stored_at(p, (u32)size);
}

/* A linked FIFO store is as frequent as a RAM store in geometry loops.
 * Keep it out of the general address resolver, including for watched writes. */
static __forceinline void store_other(u32 a, u32 v, int size)
{
    if (a - 0xCC008000u < 0x1000u) {
        WATCH(a, v);
        ++gc_mmio_writes;
        if (!gc_wgp_payload(v, (u32)size)) gc_wgp_write(v, size);
    } else write_other(a, v, size);
}

/* A tracked MEM1 store has the same address and byte order. Mark it after the
 * write without resolving the address a second time through the device path. */
static __forceinline int ram_store(u32 o, u32 size)
{
    return o <= GC_MEM1_SIZE - size && (o & ~3u) != gc_mem_watch_word;
}

void wr8(u32 a, u8 v)
{
    u32 o = (a & ~0x40000000u) - 0x80000000u;
    if (ram_store(o, 1)) {
        gc_mem1[o] = v;
        stored(o, 1);
    } else store_other(a, v, 1);
}

void wr16(u32 a, u16 v)
{
    u32 o = (a & ~0x40000000u) - 0x80000000u;
    if (ram_store(o, 2)) {
        *(u16 *)(gc_mem1 + o) = _byteswap_ushort(v);
        stored(o, 2);
    } else store_other(a, v, 2);
}

void wr32(u32 a, u32 v)
{
    u32 o = (a & ~0x40000000u) - 0x80000000u;
    if (ram_store(o, 4)) {
        *(u32 *)(gc_mem1 + o) = _byteswap_ulong(v);
        stored(o, 4);
    } else store_other(a, v, 4);
}

void wr64(u32 a, u64 v)
{
    WATCH(a, (u32)(v >> 32));
    WATCH(a + 4u, (u32)v);
    u8 *p = at(a, 8);
    if (p) {
        *(u64 *)p = _byteswap_uint64(v);
        stored_at(p, 8);
        return;
    }
    io_write(a, (u32)(v >> 32), 4);
    io_write(a + 4u, (u32)v, 4);
}

void wrf32(u32 a, f32 value)
{
    union { u32 w; f32 f; } v;
    v.f = value;
    wr32(a, v.w);
}

void wrf32d(u32 a, f64 value)
{
    /* stfs selects bits, without rounding. Only the subnormal exponent
     * interval needs the variable shift in the shared PPC helper. */
    u64 bits;
    memcpy(&bits, &value, sizeof bits);
    u32 exp = (u32)(bits >> 52) & 0x7FFu;
    u32 word = (u32)(bits >> 32) & 0xC0000000u;
    word |= (u32)(bits >> 29) & 0x3FFFFFFFu;
    wr32(a, exp - 874u <= 22u ? ppc_single_bits(value) : word);
}

void wrf64(u32 a, f64 value)
{
    union { u64 w; f64 f; } v;
    v.f = value;
    wr64(a, v.w);
}

void gc_put32(u32 a, u32 v) { wr32(a, v); }

void tc_xmsr(u32 value) { (void)value; }
/* A save helper's entry registers: nothing to compare in a run */
u32 tc_inr(u32 k) { return k == 11u ? gc_sp : k == 12u ? gc_in_r12 : 0u; }
f64 tc_inf(u32 k) { (void)k; return 0.0; }

void gc_mem_report(void)
{
    port_log("hw accesses: %lld register reads, %lld register writes; EFB %lld peeks, %lld pokes (dropped); %lld reads by a "
             "physical address (first %08x)\n", (long long)s_mmio_reads, (long long)gc_mmio_writes, (long long)s_efb_peeks,
             (long long)s_efb_pokes, (long long)s_low_reads, s_low_first);
}

void gc_state_mem(GcState *s)
{
    GC_FIELD(s_lc);
}
