/* Real scheduler and Win32 fibers with a synthetic poller and delayed worker.
 * Only the guest CPU, clock and kernel memory interfaces are stubbed. */
#include <assert.h>
#include "xbp_thread.c"

u32 port_speed_rate(void) { return 1; }
int rw_enabled = 1, xbp_state_active, xbp_state_loading;
void xbp_state_begin(void) { abort(); }
static unsigned visits;
static u8 image[1 << 20];

void rw_bytes(RwState *s, void *p, size_t n)
{
    assert(s->pos + n <= sizeof image);
    if (s->load) memcpy(p, image + s->pos, n);
    else memcpy(image + s->pos, p, n);
    s->pos += n;
}

void rw_scheduler(void)
{
    RwState s = {.data = image, .capacity = sizeof image, .load = visits++ != 0};
    rw_threads(&s);
    assert(!s.failed);
}
XbCpu xbp_cpu;
int xbp_deterministic_clock = 1, g_play_stats;
static u64 clock_ms, virt;
static u32 completed;

void port_log(const char *fmt, ...) { (void)fmt; }
void xbp_stop(const char *why, const char *detail, u32 value)
{
    fprintf(stderr, "%s %s %u\n", why, detail, value);
    exit(1);
}
void xbp_call_bind(u32 *stack, u32 depth) { (void)stack; (void)depth; }
u32 xbp_call_depth_get(void) { return 0; }
void xbp_disc_io_poll(void) {}
u32 xbp_frame_number(void) { return 0; }
u64 xbp_now_ms(void) { return clock_ms; }
u64 *host_virt_ptr(void) { return &virt; }
void pace_sleep_us(u64 us) { (void)us; }
void play_stats_idle_slow(int begin) { (void)begin; }
void xbp_free(u32 addr) { (void)addr; }
u32 rd8(u32 a) { (void)a; return 0; }
u32 rd32(u32 a) { (void)a; return 0; }
void wr8(u32 a, u32 v) { (void)a; (void)v; }
static XbpObj object;
XbpObj *xbp_obj(u32 handle) { return handle == 1 ? &object : NULL; }
u32 xbp_obj_new(u32 type, u8 header) { (void)header; assert(type == XBP_OBJ_THREAD); return 1; }
u32 xbp_alloc_stack(u32 size) { return XBP_STACK_TOP - XBP_STACK_SIZE - size; }
u8 *xbp_ram(u32 addr, u32 len)
{
    static u8 body[KTHREAD_BYTES];
    (void)addr;
    assert(len <= sizeof body);
    return body;
}
void wr32(u32 a, u32 v) { (void)a; (void)v; }

u32 xbp_guest_call(XbCpu *cpu, u32 target, u32 count, const u32 *args)
{
    (void)cpu; (void)count; (void)args;
    assert(target == 2 && clock_ms >= 10);
    ++completed;
    xbp_thread_yield(XBP_Y_YIELD, 0, 0);
    ++completed;
    return 0;
}

void xb_call(XbCpu *cpu, u32 target)
{
    (void)cpu; (void)target;
    s_t[0].prio = 1;
    xbp_thread_new(0, 2, 0, 0, 0, 0);
    XbpThread *worker = &s_t[1];
    worker->state = T_DELAY;
    worker->wake = 10;
    for (unsigned i = 0; i < 8; ++i) xbp_thread_slice();
    assert(!completed && !worker->missed_slices);
    clock_ms = 10;
    worker->susp = 1;
    for (unsigned i = 0; i < 8; ++i) xbp_thread_slice();
    assert(!completed && !worker->missed_slices);
    worker->susp = 0;
    for (unsigned turn = 0; turn < 2; ++turn) {
        for (unsigned i = 1; i < STARVED; ++i) xbp_thread_slice();
        assert(completed == turn);
        xbp_thread_slice();
        assert(completed == turn + 1 && worker->prio == 0 && !worker->missed_slices);
#ifdef RW_FIBERS
        if (!turn) {
            volatile u32 local = 0x12345678u;
            cpu->eax = 0x1357u;
            rw_park();
            assert(local == 0x12345678u && cpu->eax == 0x1357u);
            local = cpu->eax = 0;
            if (visits == 2) {
                assert(completed == 2);
                completed = 1;
                rw_thread_drop(0);
            }
        } else if (visits == 1) {
            /* Return to the first checkpoint after the worker exited. */
            assert(worker->state == T_DONE);
            rw_park();
            assert(0);
        }
#endif
    }

    /* Start a round with the poller at priority 1, then block it before the
     * new priority-0 worker has had a turn. Only that worker can finish the wait. */
    xbp_thread_new(0, 2, 0, 0, 0, 0);
    xbp_thread_yield(XBP_Y_YIELD, 0, 0);
    assert(completed == 2);
    while (completed < 4) xbp_thread_yield(XBP_Y_WAIT, 0, 1);
}

int main(void)
{
    xbp_threads_run(1);
#ifdef RW_FIBERS
    assert(visits == 2 && s_ended == 3 && s_boosts == 3);
#else
    assert(s_ended == 3 && s_boosts == 2);
#endif
    return 0;
}
