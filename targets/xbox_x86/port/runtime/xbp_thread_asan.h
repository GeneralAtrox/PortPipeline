/* Private to xbp_thread.c: what AddressSanitizer needs to know about the guest threads' fibers. Without
 * /fsanitize=address the switches are plain SwitchToFiber calls and the rest is nothing.
 * A guest thread ends without returning from its frames, so ASan's marks round their locals stay in its shadow after the
 * fiber is deleted. The next fiber, or any other allocation, can get those addresses: MechAssault's threads 7 and 8 did
 * after 5 and 6 ended, and ASan stopped on the stale marks (asan_thread.cpp:403, 2026-12-26). The marks are cleared
 * over the whole reserve as a fiber is deleted, and again below fiber_main as one starts.
 * Nearest existing: port/base/stack_clean.h - used here; it clears only the running fiber's own stack. */
#include "stack_clean.h"
#if PG_ASAN_ENABLED
/* Declared here: <sanitizer/common_interface_defs.h> is not on every Build Tools' include path. */
extern void __sanitizer_start_switch_fiber(void **fake_stack_save, const void *bottom, size_t size);
extern void __sanitizer_finish_switch_fiber(void *fake_stack_save, const void **bottom_old, size_t *size_old);

/* Win32 exposes a fiber's stack bounds only on that fiber. Its first visit
 * reports them to the scheduler before running any guest code. */
static const void *sched_bottom;
static size_t sched_size;
static void *sched_fake;

static void resume_guest(XbpThread *t)
{
    if (!t->high) SwitchToFiber(t->fiber);
    __sanitizer_start_switch_fiber(&sched_fake, (void *)t->low, t->high - t->low);
    SwitchToFiber(t->fiber);
    __sanitizer_finish_switch_fiber(sched_fake, NULL, NULL);
}

static void resume_scheduler(XbpThread *t)
{
    __sanitizer_start_switch_fiber(t->state == T_DONE ? NULL : &t->fake, sched_bottom, sched_size);
    SwitchToFiber(s_sched);
    __sanitizer_finish_switch_fiber(t->fake, &sched_bottom, &sched_size);
}

static void fiber_begin(XbpThread *t)
{
    GetCurrentThreadStackLimits(&t->low, &t->high);
    SwitchToFiber(s_sched);
    __sanitizer_finish_switch_fiber(NULL, &sched_bottom, &sched_size);
}

/* On the scheduler, before DeleteFiber gives the addresses back. */
static void fiber_unmark(const XbpThread *t)
{
    if (t->high) __asan_unpoison_memory_region((const void *)t->low, t->high - t->low);
}
#else
#define resume_guest(t) SwitchToFiber((t)->fiber)
#define resume_scheduler(t) SwitchToFiber(s_sched)
#define fiber_begin(t) ((void)0)
#define fiber_unmark(t) ((void)0)
#endif
