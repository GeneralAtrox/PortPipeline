/* Calls between translated functions (xb_rt.h's xb_call and xb_calli): the target is found in gen/tables.c's sorted
 * table and its translated body, its host role (a cut library's API) or its loud stop (the translator refused it) runs.
 * A code export of the kernel reached through a pointer (its thunk slot holds 0x80000000 | ordinal) is the kernel's
 * host call. The call stack, the last calls and the functions touched are kept for the run's report.
 *
 * Nearest existing: targets/gamecube_ppc/port/runtime/gc_call.c (a slot per text word, PowerPC argument records); an
 * x86 function takes the whole register file and its stack, so the table is searched by address. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include "xbp.h"
#include "xbp_direct_call.h"
#include "xbp_hook.h"
#include "xbp_dsound.h"
#include "xbp_rewind_internal.h"
int xbp_import_candidate(const XbpFn *f);
#if defined(XBP_LOAD_SURFACE) && XBP_LOAD_SURFACE
#include "xbp_d3dx_upload.h"
#endif
#include "base.h"

XbCpu xbp_cpu;
u8 *xbp_touched;
u32 xbp_ntouched, xbp_call_slow_mask;
u64 xbp_calls, xbp_ticks;
#define STACK_N 512u
static u32 s_stack0[STACK_N];
u32 *xbp_stack = s_stack0, xbp_depth;
#define RING_N 64u
u32 xbp_ring[RING_N], xbp_ring_at;
static u32 s_tr_lo, s_tr_hi, s_tr_n;

int xbp_call_init(void)
{
    char v[64] = {0};
    if (GetEnvironmentVariableA("XBP_TRACE_CALLS", v, sizeof v)) sscanf_s(v, "%x-%x", &s_tr_lo, &s_tr_hi);
    xbp_call_slow_mask = s_tr_hi != 0;
    for (u32 i = 1; i < xbp_fn_count; i++)
        if (xbp_fn_table[i - 1].addr >= xbp_fn_table[i].addr) return 0;
    xbp_touched = (u8 *)calloc(xbp_fn_count ? xbp_fn_count : 1u, 1);
    return xbp_touched != NULL;
}

/* Cache the immutable table entry only. Hooks, tracing, roles, import
 * slots and the active fiber are always read by xbp_run_bound. Keep
 * colliding hot targets out of the binary search on alternating calls. */
const XbpFn *xbp_recent[8192];
static const XbpFn *previous[8192];

static __declspec(noinline) const XbpFn *lookup(u32 t, u32 slot)
{
    const XbpFn *f = previous[slot];
    if (f && f->addr == t) return f;
    u32 lo = 0, hi = xbp_fn_count;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2u;
        if (xbp_fn_table[mid].addr < t) lo = mid + 1u;
        else hi = mid;
    }
    if (lo >= xbp_fn_count || xbp_fn_table[lo].addr != t) return NULL;
    previous[slot] = xbp_recent[slot];
    return xbp_recent[slot] = &xbp_fn_table[lo];
}

static __forceinline const XbpFn *find(u32 t)
{
    u32 slot = (t ^ (t >> 13)) & 8191u;
    const XbpFn *hit = xbp_recent[slot];
    return hit && hit->addr == t ? hit : lookup(t, slot);
}

const XbpFn *xbp_find_fn(u32 t)
{
    return find(t);
}

static int kernel_target(XbCpu *c, u32 t)
{
    u32 o = t ^ 0x80000000u;
    if (o >= XBP_KORD_MAX || !xbp_kernel_fns[o]) return 0;
    xbp_kernel_fns[o](c);
    return 1;
}

/* An unnamed D3D or DSOUND function that is only `jmp [slot]` into the kernel thunk table is an import stub the
 * section scan cut by address (this title's 00218d30 is D3D_FreeContiguousMemory, a jump to MmFreeContiguousMemory).
 * The kernel export takes the caller's arguments and pops them itself. Answering it as an unmodelled D3D entry
 * returned 0 and popped none, which left the stack a word short at every call. */
static int import_stub(XbCpu *c, const XbpFn *f)
{
    if (!xbp_import_candidate(f)) return 0;
    const u8 *code = xbp_ram(f->addr, 6u);
    if (!code || code[0] != 0xFFu || code[1] != 0x25u) return 0;
    u32 slot = rd32(f->addr + 2u);
    return xbp_ram(slot, 4u) && kernel_target(c, rd32(slot));
}

/* XBP_TRACE_CALLS=lo-hi (hex) logs each call into [lo, hi): depth, its first three stack arguments, eax on return */
static __forceinline int traced(u32 t)
{
    return t < s_tr_hi && t >= s_tr_lo && s_tr_n < 20000u;
}

static __forceinline int call_enter(XbCpu *c, u32 i, u32 t)
{
    int tr = traced(t);
    if (tr) s_tr_n++, port_log("call %*s%08x (%08x %08x %08x) ecx %08x\n", (int)(xbp_depth % 40u), "", t, rd32(c->esp + 4u),
                              rd32(c->esp + 8u), rd32(c->esp + 12u), c->ecx);
    if (!xbp_touched[i]) xbp_touched[i] = 1, xbp_ntouched++;
    xbp_calls++;
    xbp_ring[xbp_ring_at++ % RING_N] = t;
    if (xbp_depth < STACK_N) xbp_stack[xbp_depth] = t;
    if (++xbp_depth > 20000u) xbp_stop("deep_recursion", "the call depth passed 20000", t);
    if (xbp_hook_count && xbp_fn_hooked[i]) {
        xbp_hook_invoke(c, i);
        tr |= XBP_ENTER_HANDLED;
    }
#if defined(XBP_LOAD_SURFACE) && XBP_LOAD_SURFACE
    else if (t == XBP_LOAD_SURFACE && !xbp_legacy_video() && xbp_upload_a8(c)) tr |= XBP_ENTER_HANDLED;
#endif
    return tr;
}

static __forceinline void call_leave(const XbCpu *c, u32 t, int tr)
{
    xbp_depth--;
    if (tr & XBP_ENTER_TRACE) port_log("ret  %*s%08x -> %08x\n", (int)(xbp_depth % 40u), "", t, c->eax);
}

int xbp_call_enter(XbCpu *c, u32 i, u32 t) { return call_enter(c, i, t); }
void xbp_call_leave(const XbCpu *c, u32 t, int tr) { call_leave(c, t, tr); }

void xbp_run_bound(XbCpu *c, const XbpFn *f, u32 t)
{
    int tr = call_enter(c, (u32)(f - xbp_fn_table), t);
    if (tr & XBP_ENTER_HANDLED) {
        call_leave(c, t, tr);
        return;
    }
    if (f->role == XBP_ROLE_KERNEL_JMP) {
        if (!kernel_target(c, XBP_KSEG | f->purge)) xbp_stop("kernel", f->name, f->purge);
    } else if (f->role == XBP_ROLE_LIBC) {
        xbp_libc(f, c);
    } else if (f->role && f->role != XBP_ROLE_REFUSED && xbp_role_cut(f->role)) {
        if (!import_stub(c, f)) xbp_role(f, c);
    }
    else if (f->fn) f->fn(c);
    else xbp_stop("untranslated", f->name ? f->name : "the translator refused this function", t);
    call_leave(c, t, tr);
}

void xb_call(XbCpu *c, u32 target)
{
    const XbpFn *f = find(target);
    if (!f) {
        if (kernel_target(c, target)) return;
        xbp_stop("missing_function", "a call target the tables lack", target);
    }
    xbp_run_bound(c, f, target);
}

void xb_calli(XbCpu *c, u32 target, u32 site)
{
    const XbpFn *f = find(target);
    if (!f) {
        if (kernel_target(c, target)) return;
        port_log("indirect call or jump at %08x\n", site);
        xbp_stop("missing_function", "an indirect target the tables lack", target);
    }
    xbp_run_bound(c, f, target);
}

/* Every 16384th backward jump the console's interrupts that are due run (xbp_interrupts): a loop that spins on a
 * counter the vertical-blank callback moves sees it move, and a higher priority thread whose wait ended runs at once
 * (xbp_thread_preempt). Every 262144th the running thread's time slice ends
 * (xbp_thread_slice): a thread that spins on a flag another thread sets lets that thread run, as the console's
 * preemptive scheduler would. Counted in backward jumps, so a run repeats exactly. */
/* xbp_nx.c: how many backward jumps a native library answer may count before xb_tick's next slow step. */
u32 xbp_ticks_room(void) { return 0x4000u - (u32)(xbp_ticks & 0x3fffu); }
void xbp_ticks_add(u32 n) { xbp_ticks += n; }
u64 xbp_ticks_get(void) { return xbp_ticks; }
void xbp_ticks_set(u64 v) { xbp_ticks = v; }

void xb_tick(XbCpu *c, u32 esp)
{
    if ((++xbp_ticks & 0x3fffu) == 0) xbp_tick_slow(c, esp);
}

__declspec(noinline) void xbp_tick_slow(XbCpu *c, u32 esp)
{
    if (xbp_deterministic_clock) *host_virt_ptr() += VIRT_HZ / 10000u; /* progress while the guest polls */
    if (!xbp_state_active && !xbp_deterministic_clock) xds_pump();
    xbp_disc_io_poll();
    if (c->irq_disabled) return;
    xbp_interrupts(c, esp);
    if ((xbp_ticks & 0x3FFFFu) == 0) xbp_thread_slice();
    else xbp_thread_preempt();
}

/* A translated, side-effect-free RAM polling loop has already taken its
 * back edge. The next guest writer can only run at the interrupt check.
 * Do not skip that check, any scheduler decisions, or any virtual time. */
void xbp_poll_tick(XbCpu *c, u32 esp, u32 addr, u32 limit)
{
    if (xbp_low_ram(addr, 4) && xbp_low_ram(limit, 4)) xbp_ticks |= 0x3fffull;
    xb_tick(c, esp);
}

void xb_divide_fault(XbCpu *c, u32 addr)
{
    (void)c;
    xbp_stop("divide_fault", "a divide by zero or a quotient too big (the console raises #DE)", addr);
}

void xb_x87_stop(XbCpu *c, const char *why)
{
    (void)c;
    xbp_stop("x87", why, 0);
}

u32 xbp_guest_call(XbCpu *c, u32 fn, u32 n, const u32 *args)
{
    u32 sp = c->esp;
    for (u32 i = n; i-- > 0;) {
        c->esp -= 4u;
        wr32(c->esp, args[i]);
    }
    c->esp -= 4u;
    wr32(c->esp, 0xFFFFFFF0u); /* the return address nothing reads: the host's C stack returns */
    xb_call(c, fn);
    c->esp = sp;
    return c->eax;
}

void xbp_call_bind(u32 *stack, u32 depth) { xbp_stack = stack, xbp_depth = depth; }

/* The guest call stack for the Scrubber's draw record: up to n function addresses, innermost first. */
u32 xbp_call_stack(u32 *out, u32 n)
{
    u32 d = xbp_depth < STACK_N ? xbp_depth : STACK_N, k = 0;
    while (k < n && k < d) out[k] = xbp_stack[d - 1u - k], k++;
    return k;
}
u32 xbp_call_depth_get(void) { return xbp_depth; }
void xbp_call_depth_set(u32 depth) { xbp_depth = depth; }

/* A stop can precede thread creation or interrupt a partially bound
 * thread. Diagnostics must never cause another guest memory fault. */
static u32 trace_word(u32 address)
{
    u32 value = 0;
    const u8 *p = address && xbp_mem ? xbp_ram(address, sizeof value) : NULL;
    if (p) memcpy(&value, p, sizeof value);
    return value;
}

void xbp_trace_dump(void)
{
    const XbCpu *c = xbp_cur_cpu();
    char line[1024];
    int n = sprintf_s(line, sizeof line, "call stack (%u deep, innermost last):", xbp_depth);
    for (u32 i = xbp_depth > 24u ? xbp_depth - 24u : 0; i < xbp_depth && i < STACK_N && n < 900; i++)
        n += sprintf_s(line + n, sizeof line - n, " %08x", xbp_stack[i]);
    port_log("%s\n", line);
    n = sprintf_s(line, sizeof line, "last calls (oldest first):");
    for (u32 i = 0; i < 32u && n < 900; i++) n += sprintf_s(line + n, sizeof line - n, " %08x", xbp_ring[(xbp_ring_at - 32u + i) % RING_N]);
    port_log("%s\n", line);
    if (!c) return;
    port_log("registers: eax %08x ecx %08x edx %08x ebx %08x esp %08x ebp %08x esi %08x edi %08x\n", c->eax, c->ecx, c->edx,
             c->ebx, c->esp, c->ebp, c->esi, c->edi);
    if (!c->fs_base) return;
    u32 array = trace_word(c->fs_base + 4u), thread = trace_word(c->fs_base + 0x28u);
    port_log("pcr: tls array %08x -> %08x, current thread %08x (tls %08x), tls index %u\n", array,
             trace_word(array), thread, thread ? trace_word(thread + 0x28u) : 0,
             xbp_xbe.tls ? trace_word(trace_word(xbp_xbe.tls + 8u)) : 0);
}

void xbp_call_report(void)
{
    FILE *f = NULL;
    char p[600];
    u32 roles = 0, refused = 0, translated = 0;
    for (u32 i = 0; i < xbp_fn_count; i++) {
        roles += xbp_fn_table[i].role != 0 && xbp_fn_table[i].role != XBP_ROLE_REFUSED &&
                 xbp_fn_table[i].role != XBP_ROLE_KERNEL_JMP && xbp_fn_table[i].role != XBP_ROLE_LIBC;
        translated += xbp_fn_table[i].fn != NULL;
        refused += xbp_fn_table[i].role == XBP_ROLE_REFUSED;
    }
    port_log("touched %u of %u functions (%u translated, %u cut at a library, %u refused); calls %llu, backward jumps %llu\n",
             xbp_ntouched, xbp_fn_count, translated, roles, refused, (unsigned long long)xbp_calls,
             (unsigned long long)xbp_ticks);
    sprintf_s(p, sizeof p, "%s.touched", port_log_path());
    if (!fopen_s(&f, p, "w") && f) {
        for (u32 i = 0; i < xbp_fn_count; i++)
            if (xbp_touched && xbp_touched[i]) fprintf(f, "%08x%s%s\n", xbp_fn_table[i].addr, xbp_fn_table[i].name ? " " : "",
                                      xbp_fn_table[i].name ? xbp_fn_table[i].name : "");
        fclose(f);
    }
}

void xbp_net_calls(RwState *s) { RW(xbp_ticks); }

void rw_call(RwState *s)
{
    RW(xbp_cpu); RW(xbp_ticks); RW(xbp_ring); RW(xbp_ring_at);
}
