/* The 2 MB below the extra RAM (game.json extra_ram), in all three of its forms. Tables moved to the start of the extra
 * RAM lose what lay in front of them: on the console table[-1] is ordinary RAM, here it was an unmapped address and
 * ended the run. The guard reads as zeros and never keeps a store:
 *   play build   the views are read-only zero pages. A store faults once; its site is logged the first time, the pages
 *                it touches are opened for that one instruction (single-stepped, as aica_trap.c does), then closed and
 *                cleared, so the instruction completes whatever its form and nothing it wrote is ever read back.
 *   trap build   PORT_EXTRA_GUARD_TRAP 1, the default with /fsanitize=address, /RTC1 or a debug build: the views have
 *                no access at all. Any read or store is logged and ends the run at the faulting instruction.
 * An address below the guard still faults as before: it is no small negative index. */
#include <string.h>
#include <windows.h>
#include "port.h"

#if PORT_EXTRA_RAM

#ifndef PORT_EXTRA_GUARD_TRAP
#if defined(__SANITIZE_ADDRESS__) || defined(_DEBUG) || defined(PORT_CHECKED) || defined(__MSVC_RUNTIME_CHECKS)
#define PORT_EXTRA_GUARD_TRAP 1
#else
#define PORT_EXTRA_GUARD_TRAP 0
#endif
#endif

#define GUARD_SIZE 0x200000u
#define GUARD_PAGE 0x1000u
#define GUARD_VIEWS 3u
#define SITES 64u
#define TRAP_FLAG 0x100u

u32 sh4_r(int i); /* sh4_rt.c: the callee-saved registers the translated caller left in the register file */

static const u32 k_view[GUARD_VIEWS] = {
    GUEST_EXTRA_BASE - GUARD_SIZE, GUEST_EXTRA_MIRROR - GUARD_SIZE, GUEST_EXTRA_UNCACHED - GUARD_SIZE};
static int g_mapped[GUARD_VIEWS];
static u8 *g_alias; /* the kit's own writable view of the same pages, to clear them through */
static volatile LONG g_absorbed;

void guest_guard_init(void)
{
    HANDLE sec = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, GUARD_SIZE, NULL);
    if (!sec || (g_alias = (u8 *)MapViewOfFile(sec, FILE_MAP_ALL_ACCESS, 0, 0, GUARD_SIZE)) == NULL) {
        port_log("extra RAM guard: left out (%lu)\n", GetLastError());
        if (sec) CloseHandle(sec);
        return;
    }
    for (u32 v = 0; v < GUARD_VIEWS; v++) {
        void *at = (void *)(uintptr_t)k_view[v];
        DWORD old;
        if (MapViewOfFileEx(sec, FILE_MAP_ALL_ACCESS, 0, 0, GUARD_SIZE, at) != at) {
            port_log("extra RAM guard: view at %08x left out (%lu)\n", k_view[v], GetLastError());
            continue;
        }
        if (!VirtualProtect(at, GUARD_SIZE, PORT_EXTRA_GUARD_TRAP ? PAGE_NOACCESS : PAGE_READONLY, &old)) {
            port_log("extra RAM guard: view at %08x cannot be protected (%lu): left out\n", k_view[v], GetLastError());
            UnmapViewOfFile(at);
            continue;
        }
        g_mapped[v] = 1;
    }
    CloseHandle(sec); /* the views keep the section */
    port_log("extra RAM guard: 2 MB below each view, %s\n",
             PORT_EXTRA_GUARD_TRAP ? "any access ends the run" : "reads as zeros, stores dropped");
}

/* The faulting instruction as port.exe+OFFSET (tools/symbolize.py names the function), the guest's saved registers, and
 * the words on the stack that point into port.exe: the callers. */
static void log_access(const CONTEXT *c, u32 addr, int store)
{
    u32 lo = (u32)(uintptr_t)GetModuleHandleW(NULL), eip = (u32)c->Eip;
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)(uintptr_t)lo;
    const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(uintptr_t)(lo + (u32)dos->e_lfanew);
    const u32 *sp = (const u32 *)(uintptr_t)c->Esp;
    u32 hi = lo + nt->OptionalHeader.SizeOfImage;
    port_log("extra RAM guard: %s of %08x, below the extra RAM (a table index under 0), at port.exe+%08x: %s\n",
             store ? "store" : "read", addr, eip - lo, PORT_EXTRA_GUARD_TRAP ? "the run ends" : "dropped");
    port_log("  guest r8..r14 as the caller saved them: %08x %08x %08x %08x %08x %08x %08x\n", sh4_r(8), sh4_r(9),
             sh4_r(10), sh4_r(11), sh4_r(12), sh4_r(13), sh4_r(14));
    for (u32 i = 0, shown = 0; i < 64u && shown < 6u; i++)
        if (sp[i] > lo && sp[i] < hi) {
            port_log("  stack+%03x: port.exe+%08x\n", i * 4u, sp[i] - lo);
            shown++;
        }
}

#if !PORT_EXTRA_GUARD_TRAP
/* The pages open for the instruction this thread is stepping over; t_end 0: none */
static __declspec(thread) u32 t_view, t_start, t_end;

/* 1 the first time an instruction is seen; past SITES different ones the log stays quiet */
static int first_at(u32 eip)
{
    static u32 seen[SITES], n;
    for (u32 i = 0; i < n; i++)
        if (seen[i] == eip) return 0;
    if (n == SITES) return 0;
    seen[n++] = eip;
    return 1;
}

static void close_pages(void)
{
    DWORD old;
    VirtualProtect((void *)(uintptr_t)(k_view[t_view] + t_start), t_end - t_start, PAGE_READONLY, &old);
    memset(g_alias + t_start, 0, t_end - t_start);
    t_end = 0;
}

/* The page of the store and the next one, which an operand across a page end also needs. */
static int open_pages(u32 v, u32 off)
{
    u32 start = off & ~(GUARD_PAGE - 1u), end = start + 2u * GUARD_PAGE;
    DWORD old;
    if (end > GUARD_SIZE) end = GUARD_SIZE;
    if (t_end && t_view != v) close_pages();
    if (t_end) {
        if (t_start < start) start = t_start;
        if (t_end > end) end = t_end;
    }
    if (!VirtualProtect((void *)(uintptr_t)(k_view[v] + start), end - start, PAGE_READWRITE, &old)) return 0;
    t_view = v;
    t_start = start;
    t_end = end;
    return 1;
}
#endif

/* dispatch.c's exception handler: 1 if the exception was the guard's and the run goes on, 0 if it is not or must end. */
int guest_guard_fault(struct _EXCEPTION_POINTERS *ep)
{
    const EXCEPTION_RECORD *er = ep->ExceptionRecord;
    CONTEXT *c = ep->ContextRecord;
#if !PORT_EXTRA_GUARD_TRAP
    if (er->ExceptionCode == EXCEPTION_SINGLE_STEP) {
        if (!t_end) return 0; /* another handler's step */
        close_pages();
        c->EFlags &= ~TRAP_FLAG;
        return 1;
    }
#endif
    if (er->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || er->NumberParameters < 2 || er->ExceptionInformation[0] > 1)
        return 0;
    u32 addr = (u32)er->ExceptionInformation[1], v = 0;
    int store = er->ExceptionInformation[0] == 1;
    while (v < GUARD_VIEWS && !(g_mapped[v] && addr - k_view[v] < GUARD_SIZE)) v++;
    if (v == GUARD_VIEWS) return 0;
#if PORT_EXTRA_GUARD_TRAP
    log_access(c, addr, store);
    return 0; /* dispatch.c reports the fault and ends the run */
#else
    if (!store || !open_pages(v, addr - k_view[v])) return 0;
    InterlockedIncrement(&g_absorbed);
    if (first_at((u32)c->Eip)) log_access(c, addr, 1);
    c->EFlags |= TRAP_FLAG; /* back here after the one instruction */
    return 1;
#endif
}

void guest_guard_report(void)
{
    if (g_absorbed) port_log("extra RAM guard: %ld store(s) below the extra RAM dropped\n", g_absorbed);
}

#else

void guest_guard_init(void) {}

int guest_guard_fault(struct _EXCEPTION_POINTERS *ep)
{
    (void)ep;
    return 0;
}

void guest_guard_report(void) {}

#endif
