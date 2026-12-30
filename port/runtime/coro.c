/* Cooperative game fibers. With rewind on, switch_frame leaves the same
 * continuation on each stack, including the startup fiber. The checkpoint
 * manager is the only fiber that ever copies a parked stack. Win32's opaque
 * fiber data and the switch frame below our continuation stay private. */
#include <windows.h>
#include <stdlib.h>
#include "port.h"
#include "platform.h"
#include "dc_rewind.h"
#include "dc_net.h"
#include "stack_clean.h"

#define CORO_STACK_COMMIT 0x10000u
#define CORO_STACK_RESERVE 0x100000u

struct HostCoro {
    void *fiber;
    HostCoroFn fn;
    void *arg;
    HostCoro *next;
    u32 pins;
    u8 *sp, *top;
    struct _EXCEPTION_REGISTRATION_RECORD *seh;
};

static HostCoro g_thread;
static HostCoro *g_running;
static void *manager;
static HostCoro *live;
void (*host_coro_deleted)(HostCoro *c);

typedef struct Stack {
    HostCoro *owner;
    u8 *sp;
    u32 size;
    u8 *data;
    struct _EXCEPTION_REGISTRATION_RECORD *seh;
} Stack;

struct DcStacks {
    HostCoro *running;
    unsigned count;
    Stack stacks[1];
};

#if defined(_M_IX86) && !defined(__SANITIZE_ADDRESS__)
static Stack *loading;

/* Re-park every restored fiber before any game code resumes. This call
 * executes below the restored stack, on the fiber that owns that stack. */
static void __cdecl restored(void)
{
    ((NT_TIB *)NtCurrentTeb())->ExceptionList = loading->owner->seh;
    loading = NULL;
    SwitchToFiber(manager);
}

#ifdef __clang__
/* A direct stdcall target avoids a second indirection through the import under clang-cl. */
static __declspec(noinline) void WINAPI switch_to(void *target)
{
    SwitchToFiber(target);
}
#endif

/* x86 cdecl. Save integer registers, an aligned FXSAVE image and a
 * pointer back to the saved registers. A resumed switch may be at a different
 * depth. Pivot before copying so there is no call frame in the destination.
 * These pages were committed by this very fiber and pinned until release. */
__declspec(naked) static void __cdecl switch_frame(u8 **saved, void *target)
{
#ifndef __clang__  /* clang-cl requires an assembly-only naked body. */
    (void)saved; /* [entry esp + 4] */
    (void)target; /* [entry esp + 8] */
#endif
    __asm {
        pushad
        mov eax, esp
        sub esp, 528
        and esp, -16
        fxsave [esp]
        push eax
        mov edx, [eax+36]
        mov [edx], esp
        push dword ptr [eax+40]
#ifdef __clang__
        call switch_to
    } /* Split the register clobbers so clang-cl can allocate the call operands. */
    __asm {
#else
        call SwitchToFiber
#endif
    check_load:
        mov eax, loading
        test eax, eax
        jz resume_frame
        mov edi, [eax]Stack.sp
        mov esi, [eax]Stack.data
        mov ecx, [eax]Stack.size
        mov esp, edi
        cld
        rep movsb
        call restored
        jmp check_load
    resume_frame:
        pop eax
        fxrstor [esp]
        mov esp, eax
        popad
        ret
    }
}

static void WINAPI manage(void *unused)
{
    (void)unused;
    for (;;) {
        dc_rewind_poll();
        SwitchToFiber(g_running->fiber);
    }
}
#endif

static void park(HostCoro *from, void *to)
{
#if defined(_M_IX86) && !defined(__SANITIZE_ADDRESS__)
    if (manager) {
        from->top = (u8 *)((NT_TIB *)NtCurrentTeb())->StackBase;
        from->seh = ((NT_TIB *)NtCurrentTeb())->ExceptionList;
        switch_frame(&from->sp, to);
        port_sh4_fpu_resync(); /* back with this fiber's own MXCSR */
        return;
    }
#else
    (void)from;
#endif
    SwitchToFiber(to);
    port_sh4_fpu_resync();
}

static void WINAPI coro_main(void *p)
{
    HostCoro *c = p;
    stack_clean(1);
    port_sh4_fpu_resync();
    c->fn(c->arg);
    port_exit("host coroutine: its function returned", 1);
}

HostCoro *host_coro_self(void)
{
    if (!g_running) {
        g_thread.fiber = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiber(NULL);
        if (!g_thread.fiber) return NULL;
        live = g_running = &g_thread;
    }
    return g_running;
}

HostCoro *host_coro_create(HostCoroFn fn, void *arg)
{
    HostCoro *c;
    if (!host_coro_self()) return NULL;
    c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *c);
    if (!c) return NULL;
    c->fn = fn;
    c->arg = arg;
    c->fiber = CreateFiberEx(CORO_STACK_COMMIT, CORO_STACK_RESERVE, 0, coro_main, c);
    if (!c->fiber) {
        HeapFree(GetProcessHeap(), 0, c);
        return NULL;
    }
    c->next = live;
    live = c;
    return c;
}

HostCoro *host_coro_running(void) { return g_running ? g_running : &g_thread; }

void host_coro_switch(HostCoro *to)
{
    HostCoro *from = host_coro_self();
    if (!from || to == from) return;
    g_running = to;
    park(from, to->fiber);
}

static void retire(HostCoro *c)
{
    if (c->pins || c == &g_thread) return;
    for (HostCoro *p = live; p; p = p->next) if (p == c) return;
    DeleteFiber(c->fiber);
    HeapFree(GetProcessHeap(), 0, c);
}

void host_coro_delete(HostCoro *c)
{
    if (!c || c == g_running || c == &g_thread) return;
    if (host_coro_deleted) host_coro_deleted(c);
    HostCoro **at = &live;
    while (*at && *at != c) at = &(*at)->next;
    if (*at) *at = c->next;
    retire(c);
}

int dc_coro_init(void)
{
#if defined(_M_IX86) && !defined(__SANITIZE_ADDRESS__)
    PROCESS_MITIGATION_USER_SHADOW_STACK_POLICY policy = {0};
    if (GetProcessMitigationPolicy(GetCurrentProcess(), ProcessUserShadowStackPolicy, &policy, sizeof policy) &&
        policy.EnableUserShadowStack) return 0;
    if (host_coro_self()) manager = CreateFiberEx(CORO_STACK_COMMIT, CORO_STACK_RESERVE,
                                                 FIBER_FLAG_FLOAT_SWITCH, manage, NULL);
#endif
    return manager != NULL;
}

/* Manager -> game -> next park, with the manager's caller still on its
 * own stack. SwitchToFiber saves this continuation in the manager. */
void dc_net_advance(void) { SwitchToFiber(g_running->fiber); }

void dc_coro_park(void) { park(g_running, manager); }

void dc_coro_release(DcStacks *s)
{
    if (!s) return;
    for (unsigned i = 0; i < s->count; ++i) {
        HostCoro *c = s->stacks[i].owner;
        c->pins--;
        retire(c);
    }
    free(s);
}

DcStacks *dc_coro_capture(u32 *bytes)
{
    unsigned n = 0;
    size_t size = offsetof(DcStacks, stacks);
    for (HostCoro *c = live; c; c = c->next) {
        if (!c->sp || c->top <= c->sp) return NULL;
        size += sizeof(Stack) + (c->top - c->sp);
        n++;
    }
    DcStacks *s = malloc(size);
    if (!s) return NULL;
    u8 *data = (u8 *)(s->stacks + n);
    s->running = g_running;
    s->count = 0;
    for (HostCoro *c = live; c; c = c->next) {
        Stack *p = &s->stacks[s->count++];
        p->owner = c;
        c->pins++;
        p->size = c->top - c->sp;
        p->sp = c->sp;
        p->seh = c->seh;
        p->data = data;
        memcpy(data, c->sp, p->size);
        data += p->size;
    }
    *bytes = size;
    return s;
}

void dc_coro_restore(DcStacks *s)
{
#if defined(_M_IX86) && !defined(__SANITIZE_ADDRESS__)
    while (live) {
        HostCoro *c = live;
        live = c->next;
        retire(c);
    }
    for (unsigned i = s->count; i; --i) {
        loading = &s->stacks[i - 1];
        HostCoro *c = loading->owner;
        c->next = live;
        live = c;
        c->sp = loading->sp;
        c->seh = loading->seh;
        SwitchToFiber(c->fiber);
    }
    g_running = s->running;
#else
    (void)s;
#endif
}
