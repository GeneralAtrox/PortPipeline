/* The host side of the game's kernel and XAM imports. An import is written when a run stops on it and not before: every
 * case below names the stop (the arguments the log showed) that first needed it. The XEX holds ordinals only; the names come
 * from the Xenia export tables (data/export_names.json, data/NOTICE-xenia.txt) and each case was first identified from what the
 * callers pass, whose evidence stays in its comment. */
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xb.h"
#include "xb_rate.h"
#include "xb_net.h"
#include "xb_game.h"
#include "xb_wait_stats.h"   /* XB_WAIT_STATS=1: each thread's waits by the thread it waited on */

#include "xb_serial.h"       /* XB_SERIAL=1: check runs' guest threads take turns */

#define KRNL(imp) (xb_lib_name[(imp)->lib][1] == 'b')
#define KRNL_LIB(imp) (KRNL(imp) ? 1u : 0u)

static __declspec(thread) int t_pacer; /* this thread swaps with XB_SINGLE_PACER */

/* Keep one guest deadline across speed changes.
 * Signal exactly once, even when a timeout takes several slices. */
static DWORD guest_wait_body(HANDLE signal, DWORD n, const HANDLE *objects, BOOL all, DWORD ms)
{
    LARGE_INTEGER f = {0};
    s64 due = 0;
    DWORD got;
    if (s_check) return check_guest_wait(signal, n, objects, all, ms);
    if (ms && ms != INFINITE && (ms > 16 || port_speed_rate() > 1u)) {
        QueryPerformanceFrequency(&f);
        due = port_speed_counter() + ms * f.QuadPart / 1000;
    }
    for (;;) {
        DWORD slice = ms;
        if (due) {
            s64 left = due - port_speed_counter(), hz = f.QuadPart * port_speed_rate();
            slice = left <= 0 ? 0 : left >= hz * 16 / 1000 ? 16 : (DWORD)((left * 1000 + hz - 1) / hz);
        }
        if (!objects) Sleep(slice), got = WAIT_TIMEOUT; /* not the tick: guest KeDelayExecutionThread */
        else if (signal) got = SignalObjectAndWait(signal, *objects, slice, FALSE);
        else if (n == 1) got = WaitForSingleObject(*objects, slice);
        else got = WaitForMultipleObjects(n, objects, all, slice);
        if (got != WAIT_TIMEOUT || !due || !slice || (due && port_speed_counter() >= due)) break;
        signal = NULL;
    }
    return got;
}
static DWORD guest_wait(HANDLE signal, DWORD n, const HANDLE *objects, BOOL all, DWORD ms);   /* xb_long_wait.h: the body, timed */
#include "xb_imports_sync.h"
static int s_wait_fast, s_thread_prio;
#include "xb_check_clock.h"
#include "xb_long_wait.h"   /* guest_wait, and a guest wait over 2 s logged with its object */
#include "xb_wait_fast.h"
/* Relative kernel timers follow the same virtual counter as timed waits. Rebase
 * only pending deadlines on a speed transition. Absolute FILETIME and already
 * expired one-shots belong to the host. No callback or wait under the handle lock. */
static s64 timer_now(void)
{
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    s64 t = port_speed_counter();
    return t / f.QuadPart * 10000000 + t % f.QuadPart * 10000000 / f.QuadPart;
}

static BOOL timer_arm(HANDLE h, s64 relative, LONG period)
{
    LARGE_INTEGER due;
    LONG rate = (LONG)port_speed_rate();
    due.QuadPart = relative / rate;
    if (!due.QuadPart) due.QuadPart = -1;
    if (period > 0) period = 1 + (period - 1) / rate;
    return SetWaitableTimer(h, &due, period, NULL, NULL, FALSE);
}

static BOOL timer_change(u32 token, LARGE_INTEGER *due, LONG period)
{
    HANDLE h = host_handle(token);
    u32 i = (token - HANDLE_BASE) / 4u;
    BOOL ok = FALSE;
    AcquireSRWLockExclusive(&s_handle_lock);
    if (h && h == s_handles[i]) {
        s64 now = timer_now();
        int relative = due && due->QuadPart < 0 && due->QuadPart >= now - INT64_MAX;
        if (s_check) ok = check_arm(i, h, due, period);
        else if (!due) ok = CancelWaitableTimer(h);
        else if (relative) ok = timer_arm(h, due->QuadPart, period);
        else ok = SetWaitableTimer(h, due, period, NULL, NULL, FALSE);
        if (ok && !s_check) {
            s_timer[i].next = relative ? now - due->QuadPart : 0;
            s_timer[i].period = period;
        }
    }
    ReleaseSRWLockExclusive(&s_handle_lock);
    return ok;
}

void xb_timer_rate_changed(void)
{
    AcquireSRWLockExclusive(&s_handle_lock);
    s64 now = timer_now();
    for (u32 i = 0; i < (u32)s_handle_n; ++i) {
        if (!s_timer[i].next) continue;
        s64 left = s_timer[i].next - now, period = (s64)s_timer[i].period * 10000;
        if (left <= 0 && !period) continue;
        if (left <= 0 && period > 0) left = period + left % period;
        if (left > 0) timer_arm(s_handles[i], -left, s_timer[i].period);
    }
    ReleaseSRWLockExclusive(&s_handle_lock);
}

/* A guest thread's processor block (r13) with the fields the game reads: +0x100 the thread block, whose +0x14c is the thread id. */
static u32 new_processor_block(u32 id)
{
    u32 pcr = xb_alloc(0x10000u);
    wr32(pcr + 0x100u, pcr + 0x1000u);
    wr32(pcr + 0x1000u + 0x14cu, id);
    wr32(pcr + 0x1000u + 0x84u, XB_KPROCESS);   /* its process, the title's one (xb_mem.c) */
    wr8(pcr + 0x1000u, 6);   /* the thread block's dispatcher header (thread_object): type 6, a thread, so kevent_of refuses a wait on it */
    xb_tls_new(pcr);
    return pcr;
}

/* The processor number in a thread's block (+0x10c), from the affinity it was made with or given. The host still places the threads; the
 * number is what the game's code reads to pick per-processor data. Too Human's XMA thread (82a041b8, made for processor 4) meets the audio
 * engine's processors at a barrier (82a04b30) by that byte, and spun there for good when every block said 0: no sound frame was ever made */
static void set_processor(u32 pcr, u32 mask)
{
    unsigned p;
    for (p = 0; p < 6 && !(mask >> p & 1); p++) {}
    if (p < 6) wr8(pcr + 0x10cu, (u8)p);
}

static u32 thread_pcr(u32 handle)
{
    u32 i = (handle - HANDLE_BASE) >> 2, pcr;
    if (handle == 0xFFFFFFFEu) return tc_r13;
    if (i >= HANDLE_MAX || (handle & 3u)) return 0;
    AcquireSRWLockShared(&s_handle_lock);
    pcr = s_thread_pcr[i];
    ReleaseSRWLockShared(&s_handle_lock);
    return pcr;
}

/* What ObReferenceObjectByHandle hands back for a thread is its thread block (processor block +0x100), the guest memory the console's kernel gives: XAPI's GetExitCodeThread
 * (Full Auto's 82337780, polled each frame by 82176800 until its loader thread 82176728 ends) reads the signal state at +4 and the exit status at +0x140.
 * Until 2026-12-08 the object was the handle's token, which no memory backs. The imports that take a thread object turn it back into its handle */
static u32 thread_object(u32 handle)
{
    u32 pcr = thread_pcr(handle);
    return pcr ? rd32(pcr + 0x100u) : handle;
}

static u32 object_handle(u32 obj)
{
    u32 token = obj;
    AcquireSRWLockShared(&s_handle_lock);
    for (u32 i = 0; i < (u32)s_handle_n; i++)
        if (s_thread_pcr[i] && s_thread_pcr[i] + 0x1000u == obj) { token = HANDLE_BASE + 4u * i; break; }
    ReleaseSRWLockShared(&s_handle_lock);
    if (token == obj && tc_r13 && rd32(tc_r13 + 0x100u) == obj) return 0xFFFFFFFEu;
    return token;
}

/* The console's audio output: one client, whose routine is called on the real clock for each frame (256 samples at 48 kHz) and which submits
 * the frame, which goes to the sound output (xb_sound_driver_frame). The driver logs the peaks before and after mixing. */
#define AUDIO_DRIVER 0x41550000u
/* Keep one clock, guest stack and processor block across engine restarts.
 * The guest may free the callback context as soon as unregister returns. */
static SRWLOCK s_audio_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE s_audio_changed = CONDITION_VARIABLE_INIT;
static u32 s_audio_routine, s_audio_context, s_audio_generation;
static DWORD s_audio_thread;
static int s_audio_busy;
/* A host timer tick can be longer than a whole accelerated blank. Never
 * spin with a guest event outstanding or mix several frames under one lock. */
static void clock_wait(s64 due, s64 freq)
{
    for (;;) {
        if (s_serial && t_ser >= 0) { serial_until(due); return; }
        if (s_check) { check_until(due); return; }
        s64 left = due - port_speed_counter();
        if (left <= 0) return;
        /* Not the tick: the independent audio and VBlank interrupt threads. Sleep(1) woke on the system timer's tick,
         * up to 15.6 ms late. Slices of 1 ms at most, so a new speed applies at once. */
        s64 us = left * 1000000 / (freq * port_speed_rate());
        pace_sleep_us(us > 1000 ? 1000u : us > 0 ? (u64)us : 1u);
    }
}

static DWORD WINAPI audio_clock(LPVOID p)
{
    LARGE_INTEGER f, next = {0};
    u32 generation = 0, carry = 0;
    TcArgs a;
    xb_serial_attach((int)(INT_PTR)p);
    xb_databp_thread();
    tc_r13 = new_processor_block(serial_tid(t_ser, GetCurrentThreadId()));
    memset(&a, 0, sizeof a);
    a.sp[0] = xb_alloc(0x40000u) + 0x40000u - 0x100u;
    QueryPerformanceFrequency(&f);
    if (s_check) f.QuadPart = VIRT_HZ;
    for (;;) {
        AcquireSRWLockExclusive(&s_audio_lock);
        while (!s_audio_routine)
            serial_cv_wait(&s_audio_changed, &s_audio_lock);
        u32 routine = s_audio_routine;
        if (generation != s_audio_generation) {
            generation = s_audio_generation, carry = 0;
            wr32(a.sp[0] + 0x80u, s_audio_context);   /* 82282ad8 takes the address of the context word */
            next.QuadPart = s_check ? check_now() : port_speed_counter();
        }
        s_audio_busy = 1;
        ReleaseSRWLockExclusive(&s_audio_lock);
        a.r[0] = a.sp[0] + 0x80u;
        (void)tc_call(routine, &a);
        AcquireSRWLockExclusive(&s_audio_lock);
        s_audio_busy = 0;
        if (!s_audio_routine) WakeAllConditionVariable(&s_audio_changed);
        ReleaseSRWLockExclusive(&s_audio_lock);
        next.QuadPart += (s64)xb_period((u64)f.QuadPart * 256, 48000, &carry);
        clock_wait(next.QuadPart, f.QuadPart); /* not the tick: the game's audio routine's own clock, on its own thread */
    }
}

static u32 audio_register(u32 client, u32 out)
{
    if (!client || !out || !rd32(client)) return 0x80070057u;
    AcquireSRWLockExclusive(&s_audio_lock);
    if (s_audio_routine || s_audio_busy) {
        ReleaseSRWLockExclusive(&s_audio_lock);
        return 0x800700AAu;
    }
    if (!s_audio_thread) {
        HANDLE h = CreateThread(NULL, 16u << 20, audio_clock, (LPVOID)(INT_PTR)serial_reserve(0), STACK_SIZE_PARAM_IS_A_RESERVATION, &s_audio_thread);
        if (!h) xb_stop("import_failed", "XAudio driver thread", GetLastError());
        CloseHandle(h);
    }
    s_audio_routine = rd32(client);
    s_audio_context = rd32(client + 4);
    ++s_audio_generation;
    wr32(out, AUDIO_DRIVER);
    port_log("import XAudioRegisterRenderDriverClient routine %08x context %08x\n", s_audio_routine, s_audio_context);
    WakeConditionVariable(&s_audio_changed);
    ReleaseSRWLockExclusive(&s_audio_lock);
    return 0;
}

static u32 audio_unregister(u32 driver)
{
    AcquireSRWLockExclusive(&s_audio_lock);
    if (driver != AUDIO_DRIVER || !s_audio_routine) {
        ReleaseSRWLockExclusive(&s_audio_lock);
        return 0x80070057u;
    }
    u32 generation = s_audio_generation;
    s_audio_routine = 0;
    while (s_audio_busy && generation == s_audio_generation && GetCurrentThreadId() != s_audio_thread)
        serial_cv_wait(&s_audio_changed, &s_audio_lock);
    port_log("import XAudioUnregisterRenderDriverClient driver %08x\n", driver);
    ReleaseSRWLockExclusive(&s_audio_lock);
    return 0;
}

#ifdef XB_VBLANK_CALLBACK
/* The console's vertical blank, at the selected rate on the guest clock, on its own guest thread as the kernel's interrupt would run it. The host
 * does what Too Human's library handler 8274f528 (device) does: count the blank (device +0x40a4) and call the game's callback, the word at
 * device + XB_VBLANK_CALLBACK, with {blanks, swaps (+0x40b8), flags 0}. Its swap queue (+0x413c) stays empty: the host presents at Swap.
 * Too Human's main thread waits on an event the callback sets whenever a frame took less than a 60th of a second */
static u32 s_vblank_device;

static DWORD WINAPI vblank_clock(LPVOID p)
{
    LARGE_INTEGER f, next;
    TcArgs a;
    u32 dev = s_vblank_device, cb, data, carry = 0;
    xb_serial_attach((int)(INT_PTR)p);
    s_interrupt = 1;
    xb_databp_thread();
    tc_r13 = new_processor_block(serial_tid(t_ser, GetCurrentThreadId()));
    memset(&a, 0, sizeof a);
    a.sp[0] = xb_alloc(0x40000u) + 0x40000u - 0x100u;
    data = a.sp[0] + 0x50u;
    QueryPerformanceFrequency(&f);
    if (s_check) f.QuadPart = VIRT_HZ;
    next.QuadPart = s_check ? check_now() : port_speed_counter();
    for (;;) {
        next.QuadPart += (s64)xb_period((u64)f.QuadPart, xb_target_hz(), &carry);
        clock_wait(next.QuadPart, f.QuadPart); /* not the tick: the console's display clock */
        wr32(dev + 0x40a4u, rd32(dev + 0x40a4u) + 1u);
        xb_gpu_callbacks_run(&a);   /* InsertCallback's callbacks since the last blank (XB_GPU_CB_DEFER), here as the GPU's interrupt would run them */
        if ((cb = rd32(dev + XB_VBLANK_CALLBACK)) == 0) continue;
        wr32(data, rd32(dev + 0x40a4u));
        wr32(data + 4u, rd32(dev + 0x40b8u));
        wr32(data + 8u, 0);
        a.r[0] = data;
        (void)tc_call(cb, &a);
    }
}
#endif

void xb_vblank_start(u32 device)
{
#ifdef XB_VBLANK_CALLBACK
    if (s_vblank_device) return;
    s_vblank_device = device;
    CreateThread(NULL, 16u << 20, vblank_clock, (LPVOID)(INT_PTR)serial_reserve(0), STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    port_log("vblank: %u a second, the callback at device %08x + %x\n", xb_target_hz(), device, XB_VBLANK_CALLBACK);
#else
    (void)device;
#endif
}

#include "xb_pace_single.h"   /* XB_SINGLE_PACER */

/* An import the game calls for an effect nothing in the front end reads: answered with 0 and logged once, so the table of
 * what the port does stays honest. */
static int no_effect(const XbImp *imp, u64 *r3)
{
    static unsigned char seen[2][1024];
    unsigned l = KRNL_LIB(imp), o = imp->ord & 1023;
    if (!seen[l][o]) { seen[l][o] = 1; port_log("import %s#%u %s answered 0, no effect\n", xb_lib_name[imp->lib], imp->ord, xb_export_name(xb_lib_name[imp->lib], imp->ord)); }
    *r3 = 0;
    return 1;
}

#ifdef XB_GUEST_MODULES
#include "xb_modules.h"
#endif
#include "xb_imports_krnl.h"
#include "xb_format.h"
#include "xb_imports_krnl2.h"
#include "xb_imports_xam.h"
#include "xb_imports_more.h"

void *xb_net_event(u32 token)
{
    return token >= HANDLE_BASE && !(token & 3) && (token-HANDLE_BASE)/4 < (u32)s_handle_n
        ? host_handle(token) : NULL;
}
u32 xb_net_token(void *event) { return handle_new(event); }
u32 xb_net_close(u32 token) { return handle_close(token); }
void xb_net_notify(u32 id, u32 value) { note_post(id, value); }
void xb_net_task(u32 callback, u32 message, u32 output)
{
    TcArgs a = {0};
    u64 result;
    a.r[0] = output;
    a.r[4] = callback;
    a.r[5] = message;
    ex_create_thread(&a, &result);
}

#ifdef XB_COMMAND_LISTENER
#include "xb_offline.h"
#endif
int xb_import_call(const XbImp *imp, const TcArgs *a, u64 *r3, f64 *f1)
{
    (void)f1;
#ifdef XB_GUEST_MODULES
    if (KRNL(imp) && module_import(imp->ord, a, r3)) return 1;
#endif
    if (!KRNL(imp) && xb_net_import(imp->ord, a, r3)) return 1;
#ifdef XB_COMMAND_LISTENER
    if (!KRNL(imp) && offline_import(imp, a, r3, f1)) return 1;
#endif
    if (KRNL(imp) && xb_file_import(imp->ord, a, r3)) return 1;
    if (!KRNL(imp) && xb_content_import(imp->ord, a, r3)) return 1;
    return KRNL(imp) ? krnl_call(imp, a, r3, f1) || krnl2_call(imp, a, r3) || krnl3_call(imp, a, r3) : xam_call(imp, a, r3, f1) || xam2_call(imp, a, r3);
}
