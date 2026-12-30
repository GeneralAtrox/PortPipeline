/* Run the real scheduler. Abandon deep frames, then reuse their addresses as a stack or ordinary memory. */
#include <assert.h>
#include "xbp_thread.c"
#if !PG_ASAN_ENABLED || defined(RW_FIBERS)
#error The Xbox stack cleaning path must be enabled in this ASan build
#endif
#define RAMSZ 0x10000u
#define CYCLES 12u
enum { MAIN = 1, DIG = 2, OVER = 3, LOCAL = 200 };
int rw_enabled, xbp_state_active, xbp_state_loading, xbp_deterministic_clock = 1, g_play_stats;
void xbp_state_begin(void) { abort(); }
u32 port_speed_rate(void) { return 1; }
void rw_bytes(RwState *s, void *p, size_t n) { (void)s, (void)p, (void)n; }
void rw_scheduler(void) { assert(!rw_enabled); }
XbCpu xbp_cpu;
static u64 ms, virt;
static u8 ram[RAMSZ], body[KTHREAD_BYTES];
static unsigned done, reused;
static int mode;
static ULONG_PTR left;
static volatile unsigned total;
void port_log(const char *f, ...) { (void)f; }
void xbp_stop(const char *a, const char *b, u32 v) { fprintf(stderr, "stop: %s %s %u\n", a, b, v); exit(3); }
void xbp_call_bind(u32 *s, u32 d) { (void)s, (void)d; }
u32 xbp_call_depth_get(void) { return 0; }
void xbp_call_depth_set(u32 d) { (void)d; }
void xbp_disc_io_poll(void) {}
u32 xbp_frame_number(void) { return 0; }
u64 xbp_now_ms(void) { return ms; }
u64 *host_virt_ptr(void) { return &virt; }
void pace_sleep_us(u64 u) { (void)u; }
void play_stats_idle_slow(int b) { (void)b; }
void xbp_free(u32 a) { (void)a; }
static u32 at(u32 a) { return a & (RAMSZ - 4u); }
u32 rd8(u32 a) { return ram[at(a)]; }
u32 rd32(u32 a) { u32 v; memcpy(&v, ram + at(a), 4); return v; }
void wr8(u32 a, u32 v) { ram[at(a)] = (u8)v; }
void wr32(u32 a, u32 v) { memcpy(ram + at(a), &v, 4); }
static XbpObj object;
XbpObj *xbp_obj(u32 h) { return h == 1 ? &object : NULL; }
u32 xbp_obj_new(u32 t, u8 h) { (void)t, (void)h; return 1; }
u32 xbp_alloc_stack(u32 n) { return 0x8000u - n % 0x4000u; }
u8 *xbp_ram(u32 a, u32 n) { (void)a, (void)n; return body; }

__declspec(noinline) static void fill(volatile char *p, const volatile char *e) { while (p < e) *p++ = 1; }
__declspec(noinline) PG_NO_ASAN static void over_frames(void) /* a frame ASan never marks */
{
    char raw[24 * 1024];
    if (left >= (ULONG_PTR)raw && left + LOCAL < (ULONG_PTR)raw + sizeof raw) reused++;
    fill(raw, raw + sizeof raw);
    total += (unsigned)raw[5];
}
__declspec(noinline) static void dig(int n, void (*leave)(void))
{
    volatile char local[LOCAL];
    fill(local, local + LOCAL);
    if (!n) { left = (ULONG_PTR)local; leave(); return; }
    dig(n - 1, leave);
    total += (unsigned)local[3];
}
static void leave_exit(void) { xbp_thread_exit(); }
u32 xbp_guest_call(XbCpu *c, u32 t, u32 n, const u32 *a)
{
    (void)c, (void)n, (void)a;
    done++;
    if (t == DIG) dig(40, leave_exit);
    if (t == OVER) over_frames();
    return 0;
}
static void spawn(u32 fn)
{
    unsigned was = done;
    object.body = 0;
    xbp_thread_new(0, fn, 0, 0, 0, 0);
    while (done == was) xbp_thread_yield(XBP_Y_YIELD, 0, 0);
    for (int i = 0; i < 3; i++) xbp_thread_yield(XBP_Y_YIELD, 0, 0); /* reaped */
}
void xb_call(XbCpu *c, u32 t)
{
    (void)c, (void)t;
    for (unsigned i = 0; i < CYCLES; i++) {
        spawn(DIG);
        if (mode == 'f') { /* the dead fiber's addresses given to ordinary memory */
            char *base = (char *)(left & ~(ULONG_PTR)0xFFFF);
            char *m = VirtualAlloc(base, 0x10000u, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (!m) continue;
            reused++, fill(m, m + 0x10000);
            VirtualFree(m, 0, MEM_RELEASE);
        } else spawn(OVER);
    }
}
int main(int argc, char **argv)
{
    mode = argc > 1 ? argv[1][0] : 0;
    xbp_threads_run(MAIN);
    printf("reused=%u\n", reused);
    assert(reused && done == (mode == 'f' ? CYCLES : 2 * CYCLES) && s_ended == done + 1);
    return 0;
}
