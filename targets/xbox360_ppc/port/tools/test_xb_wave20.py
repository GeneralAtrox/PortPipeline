"""Wave 20 Windows wait handoff, clock and priority probes.
Nearest existing: test_xb_wave17.py - offscreen draw and memory checks only.
"""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

RT = Path(__file__).resolve().parents[1] / "runtime"
BASE = RT.parents[3] / "port/base"


def piece(name, begin, end=None):
    text = (RT / name).read_text(encoding="utf-8")
    start = text.index(begin)
    return text[start:text.index(end, start) if end else None]


@unittest.skipUnless(shutil.which("cl"), "requires x64 VS")
class Wave20(unittest.TestCase):
    def test_kernel(self):
        code = "\n".join([PRELUDE,
                          piece("xb_imports_sync.h", "typedef struct FastWait", "} HostEvent;") + "} HostEvent;",
                          piece("xb_imports_thread.h", "static void thread_priority"),
                          PROBE])
        with tempfile.TemporaryDirectory() as folder:
            src = Path(folder) / "check.c"
            src.write_text(code, encoding="utf-8")
            for cc in ("cl", "clang-cl"):
                if not shutil.which(cc):
                    continue
                subprocess.run([cc, "/nologo", "/W4", "/WX", "/O2",
                                f"/I{RT}", f"/I{BASE}", str(src)], cwd=folder, check=True)
                subprocess.run([str(src.with_suffix(".exe"))], cwd=folder, check=True, timeout=20)


PRELUDE = r"""
#include <windows.h>
#include <stdlib.h>
#include <assert.h>
#include "xb_rate.h"
const PortConsole port_console = {.tick_hz = 60};
#define xb_rate_option(v) port_rate_option(&port_rates, "--sim-hz", v)
static int s_wait_fast = 1, s_thread_prio = 1, t_pacer;
static u32 tc_r13, s_thread_pcr[1], s_handle_n = 1;
static HANDLE s_handles[1];
static SRWLOCK s_handle_lock = SRWLOCK_INIT;
#define HANDLE_BASE 0x7FFE2000u
static u32 rd32(u32 p) { return p + 0xf00; }
static s64 timeout;
#define rd64(p) timeout
#define xb_wait_enter() ((void)0)
#define xb_wait_leave() ((void)0)
#define ws_start() 0
#define ws_waited(t,h,x) ((void)(t))
#define WS_SIGNAL(h) ((void)0)
#define lw_limit() 0
#define wait_elapsed(a,b,c,d,e,f) ((void)0)
#define guest_wait(s,n,o,a,t) WaitForSingleObject(*(o),t)
static volatile LONG parked;
static __declspec(thread) int announced;
static BOOL park(volatile void *at, void *v, SIZE_T n, DWORD ms) {
    if (!announced) { announced = 1; InterlockedIncrement(&parked); }
    return WaitOnAddress(at, v, n, ms);
}
#define WaitOnAddress park
"""

PROBE = r"""
#include "xb_wait_fast.h"
static DWORD WINAPI waiter(void *p) { return wait_host((HostEvent *)p, 0); }
static volatile LONG lock_word;
static unsigned total;
static DWORD WINAPI worker(void *unused) {
    (void)unused;
    for (int i = 0; i < 5000; ++i) {
        spin_acquire(&lock_word);
        total++;
        spin_release(&lock_word);
    }
    return 0;
}

static void handoff(unsigned type) {
    HostEvent e = {0};
    HANDLE threads[4];
    e.type = type;
    e.h = type == 5 ? CreateSemaphoreA(NULL, 0, 4, NULL) : CreateEventA(NULL, type == 0, FALSE, NULL);
    assert(e.h);
    timeout = 0;
    assert(wait_host(&e, 1) == WAIT_TIMEOUT);
    timeout = -10001;
    assert(wait_host(&e, 1) == WAIT_TIMEOUT);
    parked = 0;
    for (int i = 0; i < 4; ++i) threads[i] = CreateThread(NULL, 0, waiter, &e, 0, NULL);
    while (parked != 4) SwitchToThread();
    if (!type) {
        WakeByAddressAll((void *)&e.epoch);
        assert(WaitForMultipleObjects(4, threads, FALSE, 5) == WAIT_TIMEOUT);
        kevent_signal(&e, 0);
        kevent_reset(&e);
    } else {
        kevent_signal(&e, 1);
        assert(WaitForMultipleObjects(4, threads, FALSE, 1000) < 4);
        assert(WaitForMultipleObjects(4, threads, TRUE, 5) == WAIT_TIMEOUT);
        if (type == 5) assert(kevent_signal(&e, 3) == 0);
        else for (int i = 0; i < 3; ++i) kevent_signal(&e, 0);
    }
    assert(WaitForMultipleObjects(4, threads, TRUE, 1000) == WAIT_OBJECT_0);
    for (int i = 0; i < 4; ++i) CloseHandle(threads[i]);
    assert(WaitForSingleObject(e.h, 0) == WAIT_TIMEOUT);
    kevent_signal(&e, 1);
    if (type == 5) {
        assert(kevent_signal(&e, 1) == 1);
        assert(wait_host(&e, 0) == 0);
    }
    assert(wait_host(&e, 0) == 0);
    assert(WaitForSingleObject(e.h, 0) == (!type ? WAIT_OBJECT_0 : WAIT_TIMEOUT));
    s_wait_fast = 0;
    kevent_signal(&e, 1);
    assert(wait_host(&e, 0) == 0);
    s_wait_fast = 1;
    CloseHandle(e.h);
}

int main(void) {
    const char *rates[] = {"60","30","120","50","144"};
    HANDLE threads[4];
    assert(xb_target_hz() == 60 && xb_rate_option(NULL) < 0);
    assert(xb_rate_option("90") < 0 && xb_rate_option("60a") < 0 && xb_rate_option("") < 0);
    for (int i = 0; i < 5; i++) {
        unsigned carry = 0, n = 0, hz = (unsigned)atoi(rates[i]);
        assert(xb_rate_option(rates[i]) == 2 && xb_target_hz() == hz && xb_target_dt() == 1.0 / hz);
        assert(port_rates.sim_hz == hz && port_console.tick_hz == 60);
        for (unsigned j = 0; j < hz; j++) n += xb_tick_samples(44100, &carry);
        assert(n == 44100 && !carry);
    }
    assert(port_rate_option(&port_rates, "--present-hz", "120") == 2);
    assert(port_rates.present_hz == 120 && xb_target_hz() == 144);
    s_handles[0] = GetCurrentThread();
    s_thread_pcr[0] = 0x10000;
    thread_priority(0x11000, INT32_MIN);
    assert(GetThreadPriority(s_handles[0]) == THREAD_PRIORITY_BELOW_NORMAL);
    thread_priority(HANDLE_BASE, INT32_MAX);
    assert(GetThreadPriority(s_handles[0]) == THREAD_PRIORITY_ABOVE_NORMAL);
    s_thread_prio = 0;
    thread_priority(0xfffffffeu, -1);
    assert(GetThreadPriority(s_handles[0]) == THREAD_PRIORITY_ABOVE_NORMAL);
    s_thread_prio = 1;
    thread_priority(0xfffffffeu, 0);
    assert(GetThreadPriority(s_handles[0]) == THREAD_PRIORITY_NORMAL);
    handoff(0);
    handoff(1);
    handoff(5);
    for (int i = 0; i < 4; ++i) threads[i] = CreateThread(NULL, 0, worker, NULL, 0, NULL);
    assert(WaitForMultipleObjects(4, threads, TRUE, 5000) == 0 && total == 20000);
    return 0;
}
"""

if __name__ == "__main__":
    unittest.main()
