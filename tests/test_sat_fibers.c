/* Real sat_task.c: guest contexts on Windows fibers whose frames a longjmp leaves. Under ASan the marks round those frames'
 * locals stay on the fiber's stack unless the kit clears them (sat_stack_clean.h). WITHOUT_CLEAN builds the kit as it was.
 *   longjmp   a context resumes its own frame from deep below it, then runs a frame over the ones left
 *   recycle   a context is dropped with frames open and the next one's fiber gets the same reserve
 * Nearest existing: port/saturn/tools/test_trapa.c - it includes the kit's own unit the same way, for the interpreter. */
#ifdef WITHOUT_CLEAN
#define SAT_STACK_CLEAN_H
#define sat_stack_clean(whole) ((void)0)
#endif
#include "sat_task.c"
#include <stdio.h>

enum { SETJMP = 0x06000100, LONGJMP = 0x06000200, SCHED = 0x06001000, DEEP = 0x06002000, NEXT = 0x06003000,
       BUF_SCHED = 0x06008000, BUF_TASK = 0x06008100, BUF_NEW = 0x06008200, STACK = 0x0600f000, LOCAL = 200 };
static u32 mem[0x4000];
static int recycle, over;
static char *left_low; /* the lowest local of the frames left behind */
static volatile unsigned total;

static u32 *word(u32 a) { return &mem[(a & 0xffffu) >> 2]; }
static void half(u32 a, u32 v) { *word(a) |= a & 2u ? v : v << 16; }
static u32 task_call(u32 target, u32 buf, u32 value)
{
    TcArgs a = {{buf, value}};
    u32 r = 0;
    if (!sat_task_call(target, &a, &r)) exit(90);
    return r;
}

/* A frame ASan does not mark, as a caller's hidden return slot is not: what it finds marked is somebody else's. */
__declspec(noinline) static void write_all(volatile char *p, const volatile char *end) { while (p < end) *p++ = 1; }
__declspec(noinline) __declspec(no_sanitize_address) static void large_frame(void)
{
    char raw[24 * 1024];
    if (left_low >= raw && left_low + LOCAL < raw + sizeof raw) over = 1; /* it lies over the frames left */
    write_all(over ? left_low + LOCAL : raw, raw + sizeof raw);           /* the first byte past the lowest one's local */
    total += (unsigned)raw[sizeof raw - 1];
}

#pragma warning(suppress : 4717) /* it ends in a longjmp */
__declspec(noinline) static void dig(int left, u32 buf)
{
    volatile char local[LOCAL];
    write_all(local, local + LOCAL);
    if (!left) {
        left_low = (char *)local;
        task_call(LONGJMP, buf, 1);
        exit(91);
    }
    dig(left - 1, buf);
    total += (unsigned)local[3];
}

static void start(u32 fn)
{
    *word(BUF_NEW + 28u) = STACK, *word(BUF_NEW + 32u) = fn;
    task_call(LONGJMP, BUF_NEW, 0);
    exit(92);
}

static u32 fn_none(u32 a, u32 b, u32 c, u32 d) { return a + b + c + d; }
static u32 fn_sched(u32 a, u32 b, u32 c, u32 d)
{
    u32 r = task_call(SETJMP, BUF_SCHED, 0);
    if (!r) start(DEEP);
    if (r == 1 && recycle) start(NEXT);
    return r + a + b + c + d;
}
static u32 fn_deep(u32 a, u32 b, u32 c, u32 d)
{
    if (recycle) dig(40, BUF_SCHED);
    if (!task_call(SETJMP, BUF_TASK, 0)) dig(40, BUF_TASK);
    large_frame();
    task_call(LONGJMP, BUF_SCHED, 2);
    return a + b + c + d;
}
static u32 fn_next(u32 a, u32 b, u32 c, u32 d)
{
    large_frame();
    task_call(LONGJMP, BUF_SCHED, 2);
    return a + b + c + d;
}

const SatFn sat_fns[] = {{SETJMP, fn_none}, {SCHED, fn_sched}, {DEEP, fn_deep}, {NEXT, fn_next}};
const int sat_nfns = 4;
SatCpu g_cpu[2];
u32 sat_entry_sp;
jmp_buf sat_state_jb;
volatile long save_state_pending;

u32 sat_call(u32 sp, u32 addr, u32 a0, u32 a1, u32 a2, u32 a3)
{
    SatCpu *c = g_cpu;
    TcArgs a = {{a0, a1, a2, a3}};
    int i = fn_index(addr);
    c->stack[c->depth++] = addr, c->sp = sp;
    u32 r = sat_task_flags[i] ? sat_task_run(&sat_fns[i], sp, &a) : sat_fns[i].fn(a0, a1, a2, a3);
    c->depth--;
    return r;
}
int sat_cpu_id(void) { return MASTER; }
u32 sat_peek32(u32 a) { return *word(a); }
void wr32(u32 a, u32 v) { *word(a) = v; }
void port_log(const char *fmt, ...) { (void)fmt; }
static volatile int stop = 1; /* the kit's unit is compiled here too: it must not see that this never returns */
void port_exit(const char *why, int rc)
{
    fprintf(stderr, "exit: %s\n", why);
    if (stop) exit(rc ? rc : 93);
}
int sat_fallback_ok(u32 a) { (void)a; return 1; }
int sat_net_silent(void) { return 0; }
void sat_state_point(u32 t, const TcArgs *a, u32 site, u32 csp) { (void)t, (void)a, (void)site, (void)csp; }
u32 sat_task_continue(u32 addr, u32 top, u32 r) { (void)addr, (void)top; return r; }
int save_state_begin(SaveStateOut *o, const char *tag, u32 v) { (void)o, (void)tag, (void)v; return 0; }
int save_state_put(SaveStateOut *o, const void *p, u32 n) { (void)o, (void)p, (void)n; return 0; }
int save_state_end(SaveStateOut *o) { (void)o; return 0; }
const u8 *save_state_find(const SaveStateIn *in, const char *tag, u32 v, u32 *n) { (void)in, (void)tag, (void)v, (void)n; return NULL; }

int main(int argc, char **argv)
{
    recycle = argc > 1 && !strcmp(argv[1], "recycle");
    for (u32 r = 8; r <= 15; r++) { /* r8..r15 at 0..28, pr at 32 */
        half(SETJMP + 2u * (r - 8u), 0x1400u | r << 4 | (r - 8u));
        half(LONGJMP + 2u * (r - 8u), 0x5040u | r << 8 | (r - 8u));
    }
    const u16 save[] = {0x002a, 0x1408, 0x000b, 0xe000}, load[] = {0x5048, 0x402a, 0x000b, 0x6053};
    for (u32 i = 0; i < 4u; i++) half(SETJMP + 16u + 2u * i, save[i]), half(LONGJMP + 16u + 2u * i, load[i]);
    for (int i = 1; i < 4; i++) *word(sat_fns[i].addr + 16u) = SETJMP;
    sat_task_init();
    if (!sat_task_on || sat_call(STACK + 0x800u, SCHED, 0, 0, 0, 0) != 2) return 94;
    printf("done over=%d\n", over);
    return 0;
}
