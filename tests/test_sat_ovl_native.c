/* Real sat_call.c and sat_interp.c: what interpreted code's call or jump to each kind of row runs, and what it charges.
 * Nearest existing: targets/saturn_sh2/tools/test_sat_native_c.c - its callers are all translated, so no interpreter. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sat.h"
#include "sat_cpu.h"
#include "sat_game.h"
#include "sat_sys.h"
#include "sat_wram.h"
#include "save_state.h"
#include "work_count.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "failure at %d: %s\n", __LINE__, #x); exit(1); } } while (0)
enum { CALLER = 0x06001000, JUMPER = 0x06001100, IMAGE = 0x06002000, NATIVE = 0x06002100, PLAIN = 0x06002200,
       ABSENT = 0x06002300, STACK = 0x0600f000 };
static int ran[4];
static u32 body(int row, u32 r) { ran[row]++; tc_steps(3, 0); return r; } /* the 3 steps of the guest code each stands for */
static u32 image(u32 a, u32 b, u32 c, u32 d) { return body(0, 40u + a + b + c + d); }
static u32 native(u32 a, u32 b, u32 c, u32 d) { return body(1, 40u + a + b + c + d); }
static u32 plain(u32 a, u32 b, u32 c, u32 d) { return body(2, 40u + a + b + c + d); }
static u32 absent(u32 a, u32 b, u32 c, u32 d) { return body(3, 40u + a + b + c + d); }
static const u32 here[4] = {0xe032000bu, 0x00090000u, 0, 0}, other[4] = {1, 2, 3, 4};
const SatFn sat_fns[] = {{IMAGE, image}, {NATIVE, native, 0, here, NULL, 1, SAT_FN_NATIVE}, {PLAIN, plain, 0, here, NULL, 1, 0},
                         {ABSENT, absent, 0, other, NULL, 1, SAT_FN_NATIVE}};
const int sat_nfns = 4;
const SatGameHooks sat_game_table = {0};

typedef struct { u32 r0, calls, reads, work, steps; int ran; } Cost;
static Cost cost(u32 target, int jump)
{
    TcArgs a = {{1, 2, 3, 4}, {11, 12, 13, 14, 15, 16, 17, 18}, {0, target, 0, 0}};
    SatCpu *c = g_cpu;
    int row = (int)((target - IMAGE) >> 8), n = ran[row];
    Cost k = {0, c->calls, sat_g_reads, (u32)g_work_now[WC_GUEST_CALLS], (u32)sat_steps, 0};
    if (jump) { /* a loaded state's interpreted frame jumps out */
        c->depth = 1, c->stack[0] = CALLER, c->ftop[1] = STACK | 2u, c->site[1] = JUMPER, c->r[1] = target;
        for (int i = 0; i < 4; i++) c->r[4 + i] = a.r[i];
        k.r0 = sat_interp_resume(0, JUMPER, STACK);
    } else {
        k.r0 = tc_call_sp(CALLER, &a, STACK);
    }
    CHECK(!c->depth);
    k.calls = c->calls - k.calls, k.reads = sat_g_reads - k.reads, k.steps = (u32)sat_steps - k.steps, k.ran = ran[row] - n;
    k.work = (u32)g_work_now[WC_GUEST_CALLS] - k.work;
    printf("%s %08x %s: r0 %u ran %d calls %u reads %u work %u steps %u\n", jump ? "jump" : "call", target, sat_time_calls ? "calls" : "interp",
           k.r0, k.ran, k.calls, k.reads, k.work, k.steps);
    return k;
}
static int charged(Cost a, Cost base, u32 calls, u32 reads)
{
    return a.calls - base.calls == calls && a.work - base.work == calls && a.reads - base.reads == reads && a.steps == base.steps;
}
static void put(u32 a, const u16 *code, int n) { for (; n--; code++, a += 2u) sat_wram_h[a & 0xfffffu] = (u8)(*code >> 8), sat_wram_h[(a & 0xfffffu) + 1u] = (u8)*code; }

int main(void)
{
    const u16 caller[] = {0x4f22, 0x410b, 0x0009, 0x4f26, 0x000b, 0x7001}; /* sts.l pr,@-r15; jsr @r1; nop; lds.l @r15+,pr; rts; add #1,r0 */
    const u16 jumper[] = {0x412b, 0x0009}, callee[] = {0xe032, 0x000b, 0x0009}; /* jmp @r1; nop / mov #50,r0; rts; nop */
    put(CALLER, caller, 6), put(JUMPER, jumper, 2);
    for (u32 a = IMAGE; a <= ABSENT; a += 0x100u) put(a, callee, 3);
    sat_fallback_on = 1;
    sat_call_init();
    for (int jump = 0; jump < 2; jump++) {
        const u32 after = jump ? 0u : 1u; /* the caller's own add #1,r0 */
        sat_time_calls = 0;
        Cost in_place = cost(PLAIN, jump); /* another overlay row's translation: its guest code is interpreted, as ever */
        CHECK(!in_place.ran && in_place.r0 == 50u + after);
        CHECK(jump || (in_place.calls == 1 && in_place.reads == 1)); /* the test's own call, the caller's lds.l */
        Cost quiet = cost(NATIVE, jump);
        CHECK(quiet.ran == 1 && quiet.r0 == 50u + after && charged(quiet, in_place, 0, 0));
        Cost gone = cost(ABSENT, jump); /* native C of code that is not in memory */
        CHECK(!gone.ran && gone.r0 == 50u + after && charged(gone, in_place, 0, 0));
        Cost full = cost(IMAGE, jump);
        CHECK(full.ran == 1 && full.r0 == 50u + after && charged(full, in_place, 1, 8));
        if (jump) continue; /* --time-model calls: every resident row is an ordinary call */
        sat_time_calls = 1;
        full = cost(IMAGE, 0);
        CHECK(full.ran == 1);
        for (u32 t = NATIVE; t <= PLAIN; t += 0x100u) {
            Cost k = cost(t, 0);
            CHECK(k.ran == 1 && charged(k, full, 0, 0));
        }
    }
    puts("passed");
    return 0;
}

/* Host services; the ones that must not be reached here abort. No call here goes to a guest task's pair, a hook or the slave. */
int sat_task_on, sat_prof_calls_on, lsv_hook, qa_watching, g_work_on = 1;
unsigned char *sat_task_flags;
__declspec(thread) u32 qa_guest_pc;
u32 sat_task_return, sat_task_result, sat_ist[2][SAT_IST_MAX], sat_interp_depth[2];
int sat_ist_n[2], sat_ist_base[2];
u64 g_work_now[WC_N];
volatile long save_state_pending;
SatTimeTrace sat_tt;
u8 sat_wram_h[SAT_WRAM_SIZE], sat_wram_l[SAT_WRAM_SIZE];
u32 sat_wram_gen[2 * SAT_WRAM_PAGES], sat_wram_epoch, sat_g_reads, sat_rd_mask = 0xffffu, sat_wr_n;
void port_log(const char *fmt, ...) { (void)fmt; }
void port_exit(const char *why, int code) { fprintf(stderr, "unexpected %s\n", why); exit(code ? code : 2); }
u32 sat_peek32(u32 a) { return _byteswap_ulong(*(const u32 *)(sat_wram_h + SAT_WRAM_AT(a))); }
u32 rd32(u32 a) { sat_g_reads++; return sat_peek32(a); }
void wr32(u32 a, u32 v) { *(u32 *)(sat_wram_h + SAT_WRAM_AT(a)) = _byteswap_ulong(v); }
u8 rd8(u32 a) { (void)a; abort(); }
u16 rd16(u32 a) { (void)a; abort(); }
void wr8(u32 a, u8 v) { (void)a, (void)v; abort(); }
void wr16(u32 a, u16 v) { (void)a, (void)v; abort(); }
u32 sat_interp_marked(u32 cpu, int depth, u32 entry, u32 top, const TcArgs *a, int args) { (void)cpu, (void)depth; return sat_interp(entry, top, a, args); }
SatNative sat_bios_native(u32 a) { (void)a; return NULL; }
u32 sat_vblank_count(void) { return 0; }
u32 sat_mem_reads(void) { return sat_g_reads; }
u8 *sat_ram_h(void) { abort(); }
u8 *sat_ram_l(void) { abort(); }
const TcArgs *sat_feat_enter(u32 fn, const TcArgs *a, SatFeat *t) { (void)fn, (void)t; return a; }
u32 sat_feat_leave(u32 fn, const TcArgs *a, u32 r) { (void)fn, (void)a; return r; }
u32 sat_task_run(const SatFn *f, u32 top, const TcArgs *a) { (void)f, (void)top, (void)a; abort(); }
int sat_task_call(u32 t, const TcArgs *a, u32 *r) { (void)t, (void)a, (void)r; abort(); }
void sat_task_cpu_off(int cpu) { (void)cpu; abort(); }
void sat_state_point(u32 t, const TcArgs *a, u32 site, u32 csp) { (void)t, (void)a, (void)site, (void)csp; abort(); }
void sat_st(SatSt *io, void *p, u32 n) { (void)io, (void)p, (void)n; abort(); }
int sat_st_loading(const SatSt *io) { (void)io; abort(); }
void sat_saved_note(u32 addr, const u32 keep[7]) { (void)addr, (void)keep; abort(); }
void sat_prof_call(u32 t) { (void)t; abort(); }
u32 sat_tt_fn(int k) { (void)k; abort(); }
void sat_mem_cpu(int id) { (void)id; abort(); }
void sat_mem_icf(int cpu) { (void)cpu; abort(); }
void sat_where(void) { abort(); }
void sat_irq_poll(void) { abort(); }
void sat_wait_poll(void) { abort(); }
void sat_perf_poll(void) { abort(); }
void sat_spin(void) { abort(); }
int sat_slave_polling(void) { abort(); }
void sat_slave_finish_poll(void) { abort(); }
void sat_slave_poll_reset(void) { abort(); }
