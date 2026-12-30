/* Translator C in the port (tools/tx_port.py): the judged runtime interface tc_rt.h over the port. Guest memory is
 * direct (a guest pointer is a host pointer), calls by guest address go through tc_call's generated glue, and the
 * translated bodies run on a guest stack where the original's was. The rest of tc_rt.h (the FPU and its modes, r8..r14,
 * FPSCR, GBR, SR, the hardware hooks, tc_halt, tc_spin, the double helpers) is sh4_rt.c's, shared with readable C. */
#include <intrin.h> /* and emmintrin.h */
#include <string.h>
#include <windows.h>
#include "platform.h"
#include "dc_devices.h"
#include "dc_observe.h"
#include "port.h"
#include "port_dispatch.h"
#include "overlay.h"
#include "sh4_context.h"
#include "tx_rt.h"
#include "prof.h"
#include "work_count.h"

/* The original's stack: the boot ROM starts the game with r15 at RAM + 0xf400, below the boot file at RAM + 0x10000 (the
 * heap runs from the boot file's end to the top of RAM). The first 1 KB stays clear. A guest thread's own stack moves g_top. */
#define TX_STACK_TOP (GUEST_RAM_BASE + 0xf400u)
#define TX_STACK_SIZE (TX_STACK_TOP - GUEST_RAM_BASE - 0x400u)
#define TX_REPORT_STEP 0x1000u

extern const PortTcChunk port_tx_chunks[]; /* generated: txcall_index.c */
extern const int port_tx_nchunks;

#include "dc_rewind_region.h"
static u32 g_sp = TX_STACK_TOP, g_top = TX_STACK_TOP, g_low = TX_STACK_TOP, g_reported = TX_STACK_TOP, g_word_calls, g_no_fn;
static PortTcRet g_last;
int port_tx_whole; /* port_tx_fpu_whole; the generated glue sets it inline */
static u32 g_rlo[4]; /* r0..r3 of the last tc_call, until a translated callee takes them */
static u32 g_slo[8]; /* tc_call's stack words, including unnamed arguments, until the translated callee takes them. */
static int g_slo_set;

typedef union {
    u32 u;
    f32 f;
} TxWord;
float port_tx_u2f(uint32_t bits)
{
    TxWord w;
    w.u = bits;
    return w.f;
}

uint32_t port_tx_f2u(float value)
{
    TxWord w;
    w.f = value;
    return w.u;
}

/* Area 5 (external devices, 0x14000000..0x17ffffff in each P0..P3 view): nothing answers on a retail Dreamcast and
 * a read returns 0 (Flycast sh4_mem.cpp ReadMem_extdev_T; the judge's TcHw "read area5"). Game code can read there, e.g. a table indexed
 * with its own stack pointer. */
#define AREA5(a) ((a) < 0xe0000000u && ((a) & 0x1c000000u) == 0x14000000u)
/* P4's reserved space (0xe4000000..0xefffffff, between the store queues and the cache arrays) answers nothing either
 * and a read returns 0 (Flycast's P4 read of an unknown address). The same stack-indexed table read lands here, not in
 * area 5, when the stack is where the console's is (area 3, TX_STACK_TOP; the judge's oracle stack gives area 5). */
#define P4_RESERVED(a) ((a) >= 0xe4000000u && (a) < 0xf0000000u)
#define ABSENT(a) (AREA5(a) || P4_RESERVED(a))
u8 rd8(u32 addr) { return ABSENT(addr) ? 0 : *(const volatile u8 *)(uintptr_t)addr; }
u16 rd16(u32 addr) { return ABSENT(addr) ? 0 : *(const volatile u16 *)(uintptr_t)addr; }
u32 rd32(u32 addr)
{
    if (ABSENT(addr)) return 0;
    u32 value = *(const volatile u32 *)(uintptr_t)addr;
    return ((addr ^ port_tx_spin_bits) & port_tx_spin_mask) ? value : port_tx_spin_read(addr, value); /* tx_spin.c */
}
u32 port_tx_rd32_slow(u32 addr) { return rd32(addr); }
f32 rdf32(u32 addr) { return port_tx_u2f(rd32(addr)); }
/* game.json sq_queue_only: a store into the window 0xe0000000..0xe3ffffff fills the hardware queue (guest_mem.c port_sq_hw), not the
 * RAM it mirrors: a drawer storing into one block and sending the queue to another overwrote blocks already sent (tc_rt_inline.h). */
#ifdef PORT_SQ_QUEUE_ONLY
#define SQ_WINDOW(a) ((a) - 0xe0000000u < 0x04000000u)
#else
#define SQ_WINDOW(a) 0
#endif
extern u8 port_sq_hw[64];
void wr8(u32 addr, u8 value) { if (SQ_WINDOW(addr)) port_tx_call_seq++, port_sq_hw[addr & 63u] = value; else *(volatile u8 *)(uintptr_t)addr = value; }
void wr16(u32 addr, u16 value) { if (SQ_WINDOW(addr)) port_tx_call_seq++, *(u16 *)(port_sq_hw + (addr & 62u)) = value; else *(volatile u16 *)(uintptr_t)addr = value; }
void wr32(u32 addr, u32 value) { if (SQ_WINDOW(addr)) port_tx_call_seq++, *(u32 *)(port_sq_hw + (addr & 60u)) = value; else *(volatile u32 *)(uintptr_t)addr = value; }
void wrf32(u32 addr, f32 value) { wr32(addr, port_tx_f2u(value)); }
void port_tx_wr32(uint32_t addr, uint32_t value) { wr32(addr, value); }

/* Prefer live arguments above tx_text.frame_bound's spare area. Host callers may lack the margin. */
#define TX_FRAME_SPARE 64u
static u32 caller_stack(const u32 *s, u32 from, u32 off)
{
    if (from > g_top || g_top - from < 32u || off > g_top - from - 4u) return 0;
    u32 last = g_top - (off < 28u ? 28u : off) - 4u;
    for (u32 start = last - from >= TX_FRAME_SPARE ? from + TX_FRAME_SPARE : from;; start = from) {
        for (u32 p = start; p <= last; p += 4u) {
            u32 i = 0;
            while (i < 8 && rd32(p + 4u * i) == s[i]) ++i;
            if (i == 8) return p;
        }
        if (start == from) return 0;
        last = start - 4u;
    }
}

uint32_t port_tx_enter(uint32_t frame, uint32_t args)
{
    u32 sp = g_sp - args;
    u32 worker = g_top < GUEST_RAM_BASE && guest_rf_stack_span(g_top - 1u);
    u32 limit = worker ? g_top - GUEST_RF_STACK_SIZE : TX_STACK_TOP - TX_STACK_SIZE;
    if ((worker && g_sp > g_top) || g_sp < limit || args > g_sp - limit || frame > sp - limit) {
        port_log("tx: guest stack overflow: a frame of %u bytes and %u bytes of arguments below %08x (floor %08x)\n",
                 frame, args, g_sp, limit);
        port_exit("translator C: guest stack overflow", 3);
    }
    /* The callee may also read unnamed arguments beyond the eight carried words via its entry r15. */
    u32 from = g_slo_set && args > 32u ? caller_stack(g_slo, g_sp, args - 4u) : 0u;
    g_sp = sp - frame;
    if (g_slo_set && args >= 32u) /* RAM, like every stack: two plain stores, the same 32 bytes */
        for (u32 i = 0; i < 32u; i += 16u) _mm_storeu_si128((__m128i *)(uintptr_t)(sp + i), _mm_loadu_si128((const __m128i *)&g_slo[i / 4u]));
    if (from)
        for (u32 off = 32u; off < args; off += 4u) wr32(sp + off, rd32(from + off));
    g_slo_set = 0;
    if (!worker && g_sp < g_low) {
        g_low = g_sp;
        if (g_reported - g_low >= TX_REPORT_STEP) {
            g_reported = g_low;
            port_log("tx: guest stack in use: %u bytes\n", TX_STACK_TOP - g_low);
        }
    }
    return sp;
}

void port_tx_leave(uint32_t sp, uint32_t args) { g_sp = sp + args; }
uint32_t *port_tx_floor(void) { return &g_sp; }
uint32_t *port_tx_top(void) { return &g_top; } /* the running stack's top: guest_ctx.c moves it per thread */

static PortTcGlue glue_search(u32 addr)
{
    for (int c = 0; c < port_tx_nchunks; c++) {
        const PortTcRow *rows = port_tx_chunks[c].rows;
        int lo = 0, hi = *port_tx_chunks[c].n - 1;
        if (hi < 0 || addr < rows[0].addr || addr > rows[hi].addr) continue;
        while (lo <= hi) {
            int mid = (lo + hi) / 2;
            if (rows[mid].addr == addr) return rows[mid].fn;
            if (rows[mid].addr < addr) lo = mid + 1;
            else hi = mid - 1;
        }
        return NULL;
    }
    return NULL;
}

/* The calls repeat a few hundred targets a frame: the last glue found for each slot (the table is fixed once the port runs). */
#define GLUE_CACHE 2048u
static struct {
    u32 addr;
    PortTcGlue fn; /* NULL: the address has no glue (the call goes to a readable function: dispatch_of) */
    const PortDispatch *dispatch;
    int set, dispatch_set;
} g_glue_cache[GLUE_CACHE];

static PortTcGlue glue_of(u32 addr)
{
    u32 slot = ((addr >> 2) ^ (addr >> 13)) % GLUE_CACHE;
    if (g_glue_cache[slot].set && g_glue_cache[slot].addr == addr) return g_glue_cache[slot].fn;
    g_glue_cache[slot].addr = addr;
    g_glue_cache[slot].fn = glue_search(addr);
    g_glue_cache[slot].set = 1;
    g_glue_cache[slot].dispatch_set = 0;
    return g_glue_cache[slot].fn;
}

/* The dispatch table's row for a folded address, kept beside its glue slot (the table is fixed once the port runs). */
static const PortDispatch *dispatch_of(u32 addr)
{
    u32 slot = ((addr >> 2) ^ (addr >> 13)) % GLUE_CACHE;
    if (!(g_glue_cache[slot].set && g_glue_cache[slot].addr == addr)) glue_of(addr);
    if (!g_glue_cache[slot].dispatch_set) {
        g_glue_cache[slot].dispatch = port_dispatch_find(addr);
        g_glue_cache[slot].dispatch_set = 1;
    }
    return g_glue_cache[slot].dispatch;
}

typedef u32(__cdecl *TxWordFn)(u32, u32, u32, u32, u32, u32, u32, u32, u32, u32, u32, u32);
typedef f32(__cdecl *TxWordFnF)(u32, u32, u32, u32, u32, u32, u32, u32, u32, u32, u32, u32);

/* A call by guest address: its glue (in overlay RAM, the loaded unit's: overlay.c), else the dispatch table's function
 * (an overlay's readable C, a prototype the glue cannot express) with r4..r7 and the 8 stack words as cdecl words (the
 * caller pops them: extra words are harmless). */
/* site: the host code that called tc_call, logged as an offset in port.exe (which port.map names). */
static u32 site_off(const void *site)
{
    return (u32)(uintptr_t)site - (u32)(uintptr_t)GetModuleHandleW(NULL);
}
#include "tx/tx_thunk.h"
#include "dc_empty_call.h"

/* SDK callbacks can start at a BRA with an argument in its delay slot or a MOV just before the translated entry.
 * The boot image still has the instructions even if guest RAM has been patched with host thunks. */
u32 port_tx_branch_target(u32 target, PortTcArgs *args)
{
    u32 size, addr = guest_fold(target), off = addr - PORT_IMAGE_BASE;
    const u8 *image = port_boot_image(&size);
    if (!image || (addr & 1u) || size < 4u || off > size - 4u) return 0;
    u32 op = image[off] | (u32)image[off + 1u] << 8;
    if ((op & 0xfc00u) == 0xd000u) return tx_indirect_thunk(image, size, off, args);
    /* A callback can enter two instructions before the translated CMP/EQ.
     * MOV #disp,R0; MOV.B @(R0,R4..R7),R0 supplies the signed state byte. */
    if ((op & 0xff00u) == 0xe000u && size - off >= 6u) {
        u32 load = image[off + 2u] | (u32)image[off + 3u] << 8;
        if ((load & 0xffcfu) == 0x004cu && image[off + 5u] == 0x88u && glue_of(addr + 4u)) {
            if (args) {
                u32 at = args->r[load >> 4 & 3u] + (u32)(s32)(s8)op;
                if (!guest_is_ram(at)) return 0;
                args->rlo[0] = (u32)(s32)(s8)rd8(at);
            }
            return addr + 4u;
        }
    }
    u32 entry = addr + 2u;
    if ((op & 0xf000u) == 0xa000u) {
        u32 disp = (op & 0xfffu) ^ 0x800u;
        entry = addr + 4u + 2u * (disp - 0x800u);
        op = image[off + 2u] | (u32)image[off + 3u] << 8;
        if (op == 0x0009u) return entry;
    }
    if ((op & 0xfc00u) != 0xe400u) return 0; /* MOV #imm,R4..R7 */
    if (args) args->r[op >> 8 & 3u] = (u32)(s32)(s8)op;
    return entry;
}

static void call_target(u32 target, const PortTcArgs *a, PortTcRet *o, int want_f, const void *site)
{
    PortTcGlue g;
    PortTcArgs thunk_args;
    const PortDispatch *d = NULL, *og = NULL;
    PortFn fn = NULL;
    u32 delta = 0;
    const char *name = "a host function";
    o->r0 = 0;
    o->fr0 = 0.0f;
    /* Older translated callers pass fr4..fr11 only in TcArgs. State-backed callers already published their changes,
     * and any floats they forwarded through a previous call are still in the active bank. */
    if (!port_tx_whole)
        for (int i = 0; i < 8; i++) port_sh4_fr[4 + i] = port_tx_f2u(a->fr[i]);
    /* r4..r7 as the callee got them: a caller reading one after the call (meta r_out) reads the callee's output, which
     * a translated callee hands back with sh4_set_r before returning (TcOut), else the argument it kept */
    for (int i = 0; i < 4; i++) port_sh4_ro[i] = a->r[i];
    for (int i = 0; i < 4; i++) port_sh4_lo[i] = a->rlo[i];
    if (target && !guest_is_ram(target)) { /* a host function pointer from readable C */
        u32 guest = dc_guest_of_host(target);
        fn = (PortFn)(uintptr_t)target;
        if (guest) target = guest;
    }
    /* overlay RAM: the loaded unit's glue (its translator C), else its function by words; never main's glue there */
    if (!fn) d = overlay_find_glue(target, &og);
    if (d) {
        g = og ? (PortTcGlue)og->fn : NULL;
        delta = overlay_delta();
    } else {
        g = glue_of(guest_fold(target));
        if (!g && !fn && !dispatch_of(guest_fold(target))) {
            if (dc_empty_call(target)) { o->r0 = a->rlo[0]; o->fr0 = sh4_fr(0); return; }
            thunk_args = *a;
            u32 dest = port_tx_branch_target(target, &thunk_args);
            if (dest && (g = glue_of(dest)) != NULL) {
                a = &thunk_args;
                for (int i = 0; i < 4; i++) port_sh4_lo[i] = a->rlo[i];
                for (int i = 0; i < 4; i++) port_sh4_ro[i] = a->r[i];
            }
        }
    }
    if (g) {
        u32 saved = tx_ovl_delta; /* a slot unit's translator C reads it; a call out of it and back sets it again */
        for (int i = 0; i < 4; i++) g_rlo[i] = a->rlo[i];
        for (int i = 0; i < 8; i++) g_slo[i] = a->s[i];
        g_slo_set = 1;
        if (d) tx_ovl_delta = delta;
        g(a, o);
        tx_ovl_delta = saved;
        for (int i = 0; i < 4; i++) g_rlo[i] = 0; /* a readable callee left them */
        g_slo_set = 0;
        return;
    }
    if (!fn) {
        if (!d) d = dispatch_of(guest_fold(target));
        if (d) fn = d->fn, name = d->name;
    }
    if (!fn && port_bios_call(target, a, o)) return; /* the boot ROM's system calls (bios_dc.c) */
    if (!fn) {
        g_no_fn++;
        if (dc_first_call(0, target))
            port_log("tx: call %08x from port.exe+%08x: no host function; returns 0 (r4..r7 %08x %08x %08x %08x, caller r0..r3 %08x %08x %08x %08x; each target is logged once; %u calls so far)\n",
                     target, site_off(site), a->r[0], a->r[1], a->r[2], a->r[3], a->rlo[0], a->rlo[1], a->rlo[2], a->rlo[3], g_no_fn);
        port_missing_dispatch(target); /* ends the run, but for bring-up */
        return;
    }
    g_word_calls++;
    if (dc_first_call(1, target))
        port_log("tx: call %08x (%s) from port.exe+%08x by argument words (each target is logged once)\n", target, name, site_off(site));
    if (want_f)
        o->fr0 = ((TxWordFnF)(uintptr_t)fn)(a->r[0], a->r[1], a->r[2], a->r[3], a->s[0], a->s[1], a->s[2],
                                              a->s[3], a->s[4], a->s[5], a->s[6], a->s[7]);
    else
        o->r0 = ((TxWordFn)(uintptr_t)fn)(a->r[0], a->r[1], a->r[2], a->r[3], a->s[0], a->s[1], a->s[2],
                                             a->s[3], a->s[4], a->s[5], a->s[6], a->s[7]);
}

static void call(u32 target, const PortTcArgs *a, PortTcRet *o, int want_f, const void *site)
{
    if (g_prof_on) prof_call(target);
    u32 at = target, seq = ++port_tx_call_seq; /* tx_spin.c's poll by call: a callee that made no call keeps it */
    work_add(WC_GUEST_CALLS, 1);
    if (g_perf_on) perf_push(guest_fold(target)); /* the sampler's call stack by original address (base/perf.h) */
    DcObserveFrame frame = {0};
    int watching = dc_observers != 0, devices = dc_devices_active != 0;
    if (watching) {
        if (at && !guest_is_ram(at) && dc_guest_of_host(at)) at = dc_guest_of_host(at); /* a host function pointer */
        dc_observe_enter(&frame, guest_fold(at), a);
    } else if (devices) dc_devices_step(0, 0, UINT32_MAX);
    if (frame.skip) memset(o, 0, sizeof *o); else call_target(target, a, o, want_f, site);
    port_sh4_lo[0] = o->r0;
    if (watching) dc_observe_leave(&frame);
    else if (devices) dc_devices_step(0, 1, UINT32_MAX);
    port_tx_poll_call(target, a, o, seq);
    if (g_perf_on) perf_pop();
}

u32 tc_call(u32 target, const PortTcArgs *args)
{
    PortTcRet o;
    call(target, args, &o, 0, _ReturnAddress());
    g_last = o;
    return o.r0;
}

f32 tc_callf(u32 target, const PortTcArgs *args)
{
    PortTcRet o;
    call(target, args, &o, 1, _ReturnAddress());
    g_last = o;
    return o.fr0;
}

/* A vblank can arrive inside tc_call's poll or a call hook. Keep its pending call data as well as the SH-4 registers. */
void port_tx_interrupt_call(u32 target)
{
    Sh4Context context;
    PortTcRet last = g_last;
    int slo_set = g_slo_set, whole = port_tx_whole;
    u32 sp = g_sp, top = g_top;
    u32 rlo[4], slo[8];
    PortTcArgs args = {0};
    sh4_context_save(&context);
    memcpy(rlo, g_rlo, sizeof rlo);
    memcpy(slo, g_slo, sizeof slo);
    tc_call(target, &args);
    sh4_context_load(&context);
    memcpy(g_rlo, rlo, sizeof rlo);
    memcpy(g_slo, slo, sizeof slo);
    g_last = last;
    g_sp = sp, g_top = top;
    g_slo_set = slo_set, port_tx_whole = whole;
}

int port_tx_fpu_whole(int whole)
{
    int was = port_tx_whole;
    port_tx_whole = whole;
    return was;
}

void port_tx_take_rlo(uint32_t *lo)
{
    for (int i = 0; i < 4; i++) {
        lo[i] = g_rlo[i];
        g_rlo[i] = 0;
    }
}

/* A stack argument beyond the eight carried words lives at the caller's r15 + off. */
uint32_t port_tx_stack_word(const PortTcArgs *a, uint32_t off)
{
    static u32 g_misses;
    u32 p = caller_stack(a->s, g_sp, off);
    if (p) return rd32(p + off);
    if (g_misses++ < 16u) port_log("tx: no caller stack holds the call's stack words; stack+%u is 0\n", off);
    return 0;
}

uint32_t port_tx_last_r0(void) { return g_last.r0; }
float port_tx_last_fr0(void) { return g_last.fr0; }
void port_tx_set_fr0(float value) { sh4_set_fr(0, value); }
float port_tx_fr_arg(int reg) { return sh4_fr(reg); }
void port_tx_scratch_result(PortTcRet *o)
{
    o->r0 = port_sh4_lo[0], o->fr0 = sh4_fr(0);
}
#include "tx/tx_direct.h"
