/* Link real Saturn dispatch, feature filtering and console identity with a
 * generated two-image fixture. No game, device, window or interpreter. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sat.h"
#include "sat_game.h"
#include "sat_identity.h"
#include "sat_direct_call.h"
#include "sat_wram.h"
#include "sat_cpu.h"
#include "sat_sys.h"
#include "console.h"
#include "work_count.h"
#include "save_state.h"
#include "qa_trace.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "failure at %d: %s\n", __LINE__, #x); exit(1); } } while (0)
/* what is in memory past the overlay's shared first words, written as the bus writes it */
static void place(u32 word)
{
    memset(sat_wram_h + 0x50, (int)(word & 0xffu), 0x30);
    sat_wram_gen[0]++;
}
static int logged;
extern int inits, resets;
u32 native_flat(u32, u32, u32, u32);
u32 native_overlay(u32, u32, u32, u32);
void port_log(const char *fmt, ...)
{
    char msg[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof msg, fmt, args);
    va_end(args);
    if (!strcmp(msg, "native_c: 3 compiled native functions, hook_count 0\n")) logged++;
}
void port_exit(const char *why, int code) { fprintf(stderr, "unexpected %s\n", why); exit(code ? code : 2); }

int main(int argc, char **argv)
{
    const u8 wanted[32] = SAT_NATIVE_BYTES;
    TcArgs a = {{1, 2, 3, 4}};
    if (argc == 2 && !strcmp(argv[1], "--version")) {
        puts(port_console.version);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "slave")) {
        (void)sat_native_ready(&sat_fns[0], 1);
        return 2; /* must refuse a master-only binding */
    }
    if (argc == 2 && !strcmp(argv[1], "sleep")) {
        sat_task_return = 1;
        (void)tc_call(0x06000000u, &a);
        return 2; /* must refuse a missing continuation */
    }
    CHECK(!SAT_CALL_HOOKS && !SAT_HOOK_COUNT && sat_nfns == 5);
    CHECK(strstr(port_console.version, "\nhook_count: 0\npatch_count: 0") != NULL);
    CHECK(port_console.native_c_digest && !memcmp(port_console.native_c_digest, wanted, sizeof wanted));
    sat_native_start();
    CHECK(logged == 1 && inits == 1 && resets == 0);
    CHECK(sat_fns[0].fn == native_flat && sat_fns[0].frame == 80);
    CHECK(tc_call(0x06000000u, &a) == 110);
    CHECK(sat_direct_call_sp(0x06000000u, &a, 0x060ff000u, &sat_fns[0]) == 110);
    CHECK(tc_call(0x06000020u, &a) == 110); /* generated caller, nativised literal call */
    CHECK(sat_fns[3].fn == native_overlay && sat_fns[3].ovl && sat_fns[3].sig);
    memset(sat_wram_h, 0x11, 0x50);
    place(0x11111111u);
    CHECK(tc_call(0x06000040u, &a) == 10); /* flat row */
    place(0x22222222u);
    CHECK(tc_call(0x06000040u, &a) == 210);
    CHECK(sat_native_ready(&sat_fns[3], 1)); /* both CPUs allowed */
    CHECK(sat_direct_ovl_call(0x06000060u, &a, 0x060ff000u, &sat_fns[4]) == 210);
    place(0);
    CHECK(tc_call(0x06000060u, &a) == 0); /* absent, even with only one binding */
    CHECK(sat_direct_call_sp(0x06000060u, &a, 0x060ff000u, &sat_fns[4]) == 0);
    sat_native_reset();
    CHECK(inits == 1 && resets == 1);
    puts("Saturn native dispatch, direct calls, overlay guards, lifecycle, log and identity passed");
    return 0;
}

/* Host services unused on the fixture's successful path. */
int sat_task_on, sat_prof_calls_on, sat_fallback_on, sat_time_calls, lsv_hook, qa_watching, g_work_on;
unsigned char *sat_task_flags;
__declspec(thread) u32 qa_guest_pc;
u32 sat_task_return;
u64 g_work_now[WC_N], sat_steps;
volatile long save_state_pending;
SatTimeTrace sat_tt;
u8 sat_wram_h[SAT_WRAM_SIZE], sat_wram_l[SAT_WRAM_SIZE];
u32 sat_wram_gen[2 * SAT_WRAM_PAGES], sat_wram_epoch, sat_g_reads, sat_rd_mask = 0xffffu, sat_wr_n;
u32 sat_peek32(u32 addr) { return _byteswap_ulong(*(const u32 *)(sat_wram_h + SAT_WRAM_AT(addr))); }
void sat_interp_resident_seen(void) {}
int sat_interp_declines(u32 addr) { return addr == 0x06000060u; }
u32 sat_vblank_count(void) { return 0; }
u32 sat_mem_reads(void) { return 0; }
void wr32(u32 addr, u32 value) { (void)addr; (void)value; }
u32 rd32(u32 addr) { (void)addr; return 0; }
void sat_irq_poll(void) { abort(); }
void sat_where(void) { abort(); }
void sat_mem_cpu(int id) { (void)id; abort(); }
void sat_prof_call(u32 target) { (void)target; abort(); }
void lsv_enter(int cpu, u32 fn) { (void)cpu; (void)fn; abort(); }
void lsv_leave(int cpu, u32 fn) { (void)cpu; (void)fn; abort(); }
int sat_fallback_ok(u32 addr) { (void)addr; abort(); }
SatNative sat_bios_native(u32 addr) { (void)addr; return NULL; }
u8 *sat_ram_h(void) { abort(); }
u8 *sat_ram_l(void) { abort(); }
void sat_saved_note(u32 addr, const u32 keep[7]) { (void)addr; (void)keep; abort(); }
void sat_state_point(u32 t, const TcArgs *a, u32 site, u32 sp)
{ (void)t; (void)a; (void)site; (void)sp; abort(); }
int sat_task_call(u32 t, const TcArgs *a, u32 *r) { (void)t; (void)a; (void)r; abort(); }
u32 sat_task_run(const SatFn *f, u32 top, const TcArgs *a) { (void)f; (void)top; (void)a; abort(); }
u32 sat_interp_pure(u32 t, u32 sp, const TcArgs *a, int *ok)
{ (void)t; (void)sp; (void)a; (void)ok; abort(); }
u32 sat_interp_marked(u32 cpu, int depth, u32 entry, u32 sp, const TcArgs *a, int stack)
{ (void)cpu; (void)depth; (void)entry; (void)sp; (void)a; (void)stack; abort(); }

u32 sat_task_result, sat_interp_depth[2];
void sat_mem_icf(int cpu) { (void)cpu; abort(); }
void sat_task_cpu_off(int cpu) { (void)cpu; abort(); }
void sat_interp_tail_next(void) { abort(); }
void sat_st(SatSt *io, void *p, u32 len) { (void)io; (void)p; (void)len; abort(); }
int sat_st_loading(const SatSt *io) { (void)io; abort(); }
u32 sat_tt_fn(int up) { (void)up; abort(); }
void sat_spin(void) { abort(); }
void sat_wait_poll(void) { abort(); }
void sat_perf_poll(void) { abort(); }
int sat_slave_worker_wait(void) { abort(); }
int sat_slave_worker_resume(void) { abort(); }
