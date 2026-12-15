/* tc_call for the whole game: a guest address is looked up in the table gen_xbox.py wrote (the game's own translated
 * functions), then in the import table (host calls). A target in neither is a stop: that function is translated next. */
#include <windows.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xb.h"
#include "qa_trace.h"
#ifdef PORT_LUA_MODS
void xb_lua_enter(u32, const u64 *);
void xb_lua_leave(u64 *);
#endif
#include "xb_game.h"
#include "perf.h"   /* the Core's sampler: every guest thread is sampled with its own call stack (perf_thread_stack, PERF_ANY) */
__declspec(thread) u32 tc_sp;
__declspec(thread) u32 tc_fpscr;
__declspec(thread) u32 tc_r13 = 0x7FFF0000u;   /* the guest thread's processor block; the main thread's is set up by xb_mem_init */
__declspec(thread) u32 tc_vr[128][4]; __declspec(thread) u64 tc_gr[32]; __declspec(thread) f64 tc_fr[32];   /* the port form's v0..v127, and r / f values a caller hands on (fn_parts.vector_abi, hand_over) */
__declspec(thread) const u64 *tc_nv;      /* the caller's r14..r31 for a funclet */
__declspec(thread) u32 tc_r12;      /* the caller r12: a funclet (a __finally block) takes its parent frame from it */
static __declspec(thread) u64 s_last_r;
static __declspec(thread) f64 s_last_f;
static const union { u64 w; f64 f; } s_f1_unset = { 0x7ff8f1f1f1f1f1f1ull };   /* a quiet NaN no thunk writes: tc_call_inner's "f1 not handed back" */
static __declspec(thread) u32 s_trace[32];
static __declspec(thread) unsigned s_trace_n;
static __declspec(thread) u32 s_stack[256];
static __declspec(thread) const TcArgs *s_frame[256];   /* each live call's TcArgs: the C++ throw's frame walk (xb_eh.h) reads ip and sp */
static __declspec(thread) u32 s_stack_arg[256][3];   /* r3..r5 of each call on the stack, for a stop's report */
static __declspec(thread) unsigned s_depth;
static __declspec(thread) int s_listed;
/* With --perf-sample, while the sampler samples (g_perf_live): this thread's calls through the lookup, by what answered them
 * (a translated function, an import, a library entry). Written at exit per thread (perf_kit_report), so the call count and the
 * samples cover the same stretch. Off, the cost is one test of g_perf_live per call */
enum { CALL_FN, CALL_IMP, CALL_LIB, CALL_KINDS };
static __declspec(thread) u64 s_calls[CALL_KINDS];
static volatile LONG64 s_calls_gone[CALL_KINDS];   /* threads that ended */
static unsigned char *s_touched;
static unsigned s_touched_n;
static u32 s_first[48];   /* the first functions called, in order: where a run began to go wrong */
#include "xb_jmp.h"   /* the game's setjmp and longjmp: xb_setjmp_slot, xb_setjmp_landed, xb_longjmp */
#include "xb_call_trace.h"
#include "xb_funclet.h"
#include "xb_guest_switch.h"
static u64 tc_call_inner(u32 target, const TcArgs *args, unsigned thunks, const XbFn *known);
/* Recover leaf thunks omitted from the translated table. Only recognize the
 * exact instruction sequences in the loaded image. */
static u32 thunk_target(u32 at, const TcArgs *args, u64 *r3, u32 *r12)
{
    if ((at & 3u) || !xb_mem_in_image(at, 8u)) return 0;
    u32 first = rd32(at), second = rd32(at + 4u);
    *r3 = args->r[0];
    *r12 = args->r12[0];
    u32 unwind = xb_shared_funclet(at, first, args);
    if (unwind) return unwind;
    /* A virtual tail call may first load the receiver through a member pointer.
     * lwz r3,member(r3) / lwz r11,0(r3) / lwz r11,slot(r11) / mtctr r11 / bctr.
     * A direct virtual thunk uses r12 for the vtable instead. */
    int member = (first & 0xffff0000u) == 0x80630000u && second == 0x81630000u;
    if (member && xb_mem_in_image(at, 20u)) {
        u32 ptr = (u32)*r3 + (s16)first;
        if (!xb_mem_readable(tc_port_address(ptr), 4u)) return 0;
        *r3 = rd32(ptr);
        first = second;
        at += 4u;
        second = rd32(at + 4u);
    }
    if (((first == 0x81830000u && (second & 0xffff0000u) == 0x816c0000u) ||
         (first == 0x81630000u && (second & 0xffff0000u) == 0x816b0000u)) &&
        xb_mem_in_image(at, 16u) && rd32(at + 8u) == 0x7d6903a6u && rd32(at + 12u) == 0x4e800420u) {
        u32 self = (u32)*r3;
        if (!self || !xb_mem_readable(tc_port_address(self), 4u)) return 0;
        u32 table = rd32(self), slot = table + (s16)second;
        if (!table || !xb_mem_readable(tc_port_address(slot), 4u)) return 0;
        if (first == 0x81830000u) *r12 = table;
        tc_gr[11] = rd32(slot);
        return (u32)tc_gr[11] & ~3u;
    }
    /* A switch may branch directly to a constant argument stub that has no catalogue entry.
     * lis r11,hi / addi r3,r11,lo / b target. Both immediates are signed on the 64-bit guest. */
    if ((first & 0xffff0000u) == 0x3d600000u && (second & 0xffff0000u) == 0x386b0000u &&
        xb_mem_in_image(at, 12u) && (rd32(at + 8u) & 0xfc000001u) == 0x48000000u) {
        tc_gr[11] = (u64)(s32)(first << 16);
        *r3 = tc_gr[11] + (s16)second;
        second = rd32(at + 8u);
        at += 4u;
    } else if ((first & 0xffff0000u) == 0x38630000u && (second & 0xfc000001u) == 0x48000000u) {
        *r3 += (s16)first;
    } else return 0;
    u32 disp = (u32)((s32)(second << 6) >> 6) & ~3u;
    return second & 2u ? disp : at + 4u + disp;
}
static __declspec(noinline) u64 call_thunk(u32 target, const TcArgs *args, unsigned thunks, u64 r3, u32 r12)
{
    TcArgs next = *args;
    next.r[0] = r3;
    next.r12[0] = r12;
    return tc_call_inner(target, &next, thunks + 1u, NULL);
}
/* The word at a guest address for a trace line, or 0 where nothing is committed there (an argument that is a number, not a pointer) */
static u32 trace_word(u32 a)
{
    MEMORY_BASIC_INFORMATION m;
    if (a < 0x10000u || (a & 3u) || !VirtualQuery(tc_base + a, &m, sizeof m) || m.State != MEM_COMMIT) return 0;
    return rd32(a);
}
#ifdef XB_TRACE_PARAMS
/* XB_TRACE_PARAMS (xb_game.h) {target, argument register, effect field, permutation key, handle address, entry size, name field}: at a traced
 * call of target (XB_TRACE, XB_TRACE_AT), the handle word and the name word of each pixel-shader parameter of the effect's permutation (the
 * game's hash map: buckets at +0x18, mask +0x1c minus 1, 12-byte nodes at +0xc of next, key, value; the value's first word the parameter list,
 * its entries at +4, count at +8), with any name string an entry points at: which parameter a draw matches the handle with */
static void trace_params(u32 target, const TcArgs *a)
{
    static const u32 tp[7] = XB_TRACE_PARAMS;
    u32 fx, slot, node = 0, list, base, n, i, k;
    if (target != tp[0]) return;
    fx = trace_word((u32)a->r[tp[1]] + tp[2]);
    port_log("trace params %08x: effect %08x, handle %08x", target, fx, trace_word(tp[4]));
    if (!fx || !trace_word(fx + 0x18) || (int)trace_word(fx + 0x10) <= 0) { port_log(", no permutations\n"); return; }
    for (slot = trace_word(trace_word(fx + 0x18) + 4 * ((trace_word(fx + 0x1c) - 1) & tp[3])), i = 0; slot != ~0u && i < 64; slot = trace_word(node), i++) {
        node = trace_word(fx + 0xc) + slot * 12;
        if (trace_word(node + 4) == tp[3]) break;
    }
    if (slot == ~0u || i == 64) { port_log(", no permutation %x\n", tp[3]); return; }
    list = trace_word(trace_word(node + 8)), base = trace_word(list + 4), n = trace_word(list + 8);
    port_log(", permutation %x pixel parameters %08x: %u\n", tp[3], list, n);
    for (i = 0; i < n && i < 24; i++) {
        u32 e = base + i * tp[5];
        char name[48] = "";
        for (k = 0; k < 4 && !name[0]; k++) {   /* a word of the entry that points at a printable name */
            u32 s = trace_word(e + 4 * k), j;
            if (!s || !trace_word(s & ~3u)) continue;
            for (j = 0; j < 47; j++) { u8 c = rd8(s + j); if (!c) break; if (c < 32 || c > 126) { j = 0; break; } name[j] = (char)c; }
            name[j] = 0;
        }
        port_log("trace params   %u: name word %08x%s, words %08x %08x %08x %08x \"%s\"\n", i, trace_word(e + tp[6]), trace_word(e + tp[6]) == trace_word(tp[4]) ? " = handle" : "",
                 trace_word(e), trace_word(e + 4), trace_word(e + 8), trace_word(e + 12), name);
    }
}
#endif
/* XB_FAULT: a test's planted fault on the game's own path, for the paths a normal run never takes (the C++ throw and longjmp, both
 * error-only in Too Human). Up to four ';'-separated specs, each fired once per run:
 *   zero:TARGET@CALLER#N     the Nth call (default the first) of TARGET made by CALLER returns 0 without running (an allocator that
 *                            fails: Lua's luaM_realloc
 *                            then raises its memory error, which longjmps to luaD_rawrunprotected)
 *   garble:TARGET:REG:BYTES  before the first call of TARGET, BYTES bytes at the guest pointer in register REG become 0xA5 (a tree file
 *                            the SpeedTree parser cannot read, which throws to its loader's catch)
 * Each firing is a log line. Unset, the cost is one test of a flag per call. */
typedef struct { int kind; u32 target, caller, reg, bytes; volatile LONG skip, fired; } XbFault;
static XbFault s_fault[4];
static int s_fault_n = -1;
static void fault_setup(void)
{
    const char *e = getenv("XB_FAULT");
    int n = 0;
    while (e && *e && n < 4) {
        XbFault *f = &s_fault[n];
        char *end;
        memset(f, 0, sizeof *f);
        if (!strncmp(e, "zero:", 5)) {
            f->kind = 1, f->target = (u32)strtoul(e + 5, &end, 16);
            f->caller = *end == '@' ? (u32)strtoul(end + 1, &end, 16) : 0;
            f->skip = *end == '#' ? (LONG)strtoul(end + 1, &end, 10) - 1 : 0;
        } else if (!strncmp(e, "garble:", 7)) {
            f->kind = 2, f->target = (u32)strtoul(e + 7, &end, 16);
            f->reg = *end == ':' ? (u32)strtoul(end + 1, &end, 10) : 4;
            f->bytes = *end == ':' ? (u32)strtoul(end + 1, &end, 0) : 16;
        } else break;
        port_log("fault planted: %s %08x reg/caller %08x bytes %u (XB_FAULT)\n", f->kind == 1 ? "zero" : "garble", f->target,
                 f->kind == 1 ? f->caller : f->reg, f->bytes);
        n++;
        e = strchr(end, ';') ? strchr(end, ';') + 1 : NULL;
    }
    s_fault_n = n;
}
/* 1: the call is taken by a fault (r3 0) */
static int fault_at(u32 target, const TcArgs *args)
{
    int k;
    for (k = 0; k < s_fault_n; k++) {
        XbFault *f = &s_fault[k];
        if (f->target != target || f->fired) continue;
        if (f->kind == 1 && (!f->caller || xb_caller(0) == f->caller) && InterlockedDecrement(&f->skip) < 0 && !InterlockedExchange(&f->fired, 1)) {
            port_log("fault fired: zero %08x from %08x (frame %u, depth %u)\n", target, xb_caller(0), xb_frame_number(), s_depth);
            return 1;
        }
        if (f->kind == 2 && f->reg >= 3 && f->reg <= 10 && !InterlockedExchange(&f->fired, 1)) {
            u32 p = (u32)args->r[f->reg - 3], i;
            if (!trace_word(p & ~3u)) { port_log("fault fired: garble %08x r%u=%08x is no guest pointer: nothing done\n", target, f->reg, p); continue; }
            for (i = 0; i < f->bytes; i++) tc_base[p + i] = 0xA5;
            port_log("fault fired: garble %08x r%u=%08x, %u bytes (frame %u, from %08x)\n", target, f->reg, p, f->bytes, xb_frame_number(), xb_caller(0));
        }
    }
    return 0;
}
/* XB_PADLOG (bring-up, off by default): each change of the buttons import 401 gives the game, each keystroke of import 408 (xb_imports_xam.h),
 * and each call of Too Human's camera-style handlers 82632bb0 and 82632c58 (D-pad Up and Down in TH1Input.ini), with the vertical blank, so a
 * run shows what reached the game's D-pad. XB_PADLOG_HOLD=<host button bits, hex> holds those host buttons on player 1 and applies the
 * player's assignments (--bind-...) to them, as a real pad's press would be (console_x360.c). Set by xb_pads_poll's first call */
int xb_padlog = -1;
int xb_padlog_on(void)
{
    if (xb_padlog < 0) xb_padlog = getenv("XB_PADLOG") != NULL;
    return xb_padlog;
}
static u64 call_traced(u32 target, const TcArgs *args, const XbFn *known)
{
    u64 r;
    int w = watched(target);
    if (xb_padlog > 0 && (target == 0x82632bb0u || target == 0x82632c58u))
        port_log("padlog: call %08x from %08x (vertical blank %u)\n", target, xb_caller(0), xb_frame_number());
    if (s_fault_n) {
        if (s_fault_n < 0) fault_setup();
        if (s_fault_n && fault_at(target, args)) return 0;
    }
#ifdef XB_FLOW_CALLS
    if (target >= XB_FLOW_LO && target <= XB_FLOW_HI) xb_flow_call(target, args);
#endif
    if (w) {   /* r3@ and r4@: the first word of each argument that points into guest memory, so a call on an object names its class (vtable) */
        u32 a3 = (u32)args->r[0], a4 = (u32)args->r[1];
        port_log("trace call %08x (frame %u, host thread %lu) r3=%llx r4=%llx r5=%llx r6=%llx r7=%llx r3@=%08x r4@=%08x from %08x %08x %08x\n", target, xb_frame_number(), GetCurrentThreadId(), args->r[0], args->r[1], args->r[2], args->r[3], args->r[4],
                 trace_word(a3), trace_word(a4),
                 s_depth ? s_stack[(s_depth - 1) & 255] : 0, s_depth > 1 ? s_stack[(s_depth - 2) & 255] : 0, s_depth > 2 ? s_stack[(s_depth - 3) & 255] : 0);
#ifdef XB_TRACE_PARAMS
        trace_params(target, args);
#endif
    }
    if (s_arglog_t == ~0u) {
        const char *e = getenv("XB_ARGLOG");
        s_arglog_c = e && strchr(e, '@') ? (u32)strtoul(strchr(e, '@') + 1, NULL, 16) : 0;
        s_arglog_t = e ? (u32)strtoul(e, NULL, 16) : 0;
    }
    if (s_arglog_t && target == s_arglog_t && (!s_arglog_c || xb_caller(0) == s_arglog_c || xb_caller(1) == s_arglog_c || xb_caller(2) == s_arglog_c)) {
        long n = InterlockedIncrement(&s_argring_n) - 1;
        ArgRec *a = &s_argring[n & 7];
        unsigned k;
        a->tid = GetCurrentThreadId(), a->frame = xb_frame_number();
        for (k = 0; k < 6; k++) a->r[k] = (u32)args->r[k];
        for (k = 0; k < 8; k++) a->w3[k] = trace_word((u32)args->r[0] + 4 * k), a->w4[k] = trace_word((u32)args->r[1] + 4 * k);
        for (k = 0; k < 3; k++) a->up[k] = xb_caller(k);
        if (n < 8) arglog_line("arglog ", n, a);
    }
    {   /* XB_TRACE_DUMP=<bytes>: for a traced call, the words at r4 before it and at r3 after it, when the first word r3 points at comes back a NaN
         * (the first three calls too): which input made a matrix NaN */
        static int dump_n = -1, said;
        u32 pre[64], k, n;
        if (dump_n < 0) dump_n = getenv("XB_TRACE_DUMP") ? (int)strtoul(getenv("XB_TRACE_DUMP"), NULL, 0) : 0;
        n = dump_n > 256 ? 64 : (u32)dump_n / 4;
        if (w && n)
            for (k = 0; k < n; k++) pre[k] = trace_word((u32)args->r[1] + 4 * k);
        r = tc_call_inner(target, args, 0, known);
        if (w && n && (said < 3 || ((trace_word((u32)args->r[0]) & 0x7f800000u) == 0x7f800000u && said < 13))) {
            said++;
            port_log("trace dump %08x r4 before:", target);
            for (k = 0; k < n; k++) port_log(" %08x", pre[k]);
            port_log("\ntrace dump %08x r3 after:", target);
            for (k = 0; k < 64; k++) port_log(" %08x", trace_word((u32)args->r[0] + 4 * k));
            port_log("\n");
        }
    }
    if (w) port_log("trace ret  %08x -> %llx\n", target, r);
    return r;
}
static u64 tc_call_inner(u32 target, const TcArgs *args, unsigned thunks, const XbFn *known)
{
    const XbFn *fn;
    const XbImp *imp;
    u64 r3 = 0;
    f64 f1 = 0.0;
    u32 saved = tc_sp;
    unsigned i;
    if (xb_suspends) xb_thread_safe_point();   /* NtSuspendThread stops a thread here (xb_imports.c) */
    s_trace[s_trace_n++ & 31] = target;
    tc_sp = args->sp[0];
    tc_r12 = args->r12[0];
    tc_nv = args->nv;
    s_stack_arg[s_depth & 255][0] = (u32)args->r[0];
    s_stack_arg[s_depth & 255][1] = (u32)args->r[1];
    s_stack_arg[s_depth & 255][2] = (u32)args->r[2];
    s_frame[s_depth & 255] = args;
    s_stack[s_depth++ & 255] = target;
    if (!s_listed) thread_listed();
    i = xb_boundary_count;
    fn = known ? known : resolve_fn(target, &i);
    if (g_perf_live) s_calls[i < xb_boundary_count ? CALL_LIB : fn ? CALL_FN : CALL_IMP]++, xb_prof_call(s_depth > 1 ? s_stack[(s_depth - 2) & 255] : 0u, target);
    if (i < xb_boundary_count) {
        if (!xb_lib_entry(target, args, &r3, &f1)) {
            char d[160];
            sprintf_s(d, sizeof d, "r3=%llx r4=%llx r5=%llx r6=%llx r7=%llx r8=%llx", args->r[0], args->r[1], args->r[2], args->r[3],
                      args->r[4], args->r[5]);
            xb_stop("library_entry", d, target);
        }
    } else if (fn) {
        unsigned t = (unsigned)(fn - xb_fn_table);
        if (!s_touched) s_touched = (unsigned char *)calloc(xb_fn_count, 1);
        if (!s_touched[t]) { s_touched[t] = 1; if (s_touched_n < 48) s_first[s_touched_n] = target; s_touched_n++; }
        /* A body that never writes r3 is void and leaves this alone, and on the console r3 still holds what it came in with: 82e21458 reads a bool through the pointer its
         * comparer 82db14a8 got, which that comparer only writes to */
        r3 = args->r[0];
        /* f1 after a thunk that never hands it back (a void or integer xg_, no *out_f1): what the register holds at the body's return on
         * the console. With no call in the body that is the caller's f1 (8e1fa900: Full Auto's FOV); after one it is what the body's last
         * call left in f1 (s_last_f). Too Human's FaceFX link 829f6308 is a '?' function, so its integer thunk drops the float its tail
         * call `return linkFn->Transform(...)` returned: with the caller's f1 instead, every face-graph link took a stale value and the
         * morph targets pushed the lids through the eyes */
        s_last_f = args->f[0];
        f1 = s_f1_unset.f;
        if (qa_watching) qa_guest_pc = target;
#ifdef PORT_LUA_MODS
        xb_lua_enter(target, args->r);
#endif
        if (!xb_guest_override(target, args, &r3, &f1)) fn->fn(args->r, args->f, &r3, &f1);
#ifdef PORT_LUA_MODS
        xb_lua_leave(&r3);
#endif
#ifdef XB_XMA_SUBMIT
        if (target == XB_XMA_SUBMIT) xb_xma_submitted((u32)args->r[0]);
#ifdef XB_XMA_SUBMIT_FMOD
        if (target == XB_XMA_SUBMIT_FMOD) xb_xma_submitted((u32)args->r[0]);
#endif
#endif
        /* Each setjmp belongs to its translated C frame. PQ2's JPEG probes reuse a stack address
         * with different buffers. Retire all of this frame's slots as soon as its host function returns. */
        while (s_jmp_n && s_jmp[s_jmp_n - 1].depth >= s_depth) s_jmp_n--;
        if (!memcmp(&f1, &s_f1_unset.f, sizeof f1)) f1 = s_last_f;
    } else if ((imp = find_imp(target)) != NULL) {
        if (!xb_import_call(imp, args, &r3, &f1)) {
            char d[160];
            sprintf_s(d, sizeof d, "%s #%u %s thunk %08x r3=%llx r4=%llx r5=%llx r6=%llx", xb_lib_name[imp->lib], imp->ord,
                      xb_export_name(xb_lib_name[imp->lib], imp->ord), imp->thunk, args->r[0], args->r[1], args->r[2], args->r[3]);
            xb_stop("import", d, ((u32)imp->lib << 16) | imp->ord);
        }
        if (s_imp_calls && imp >= xb_imp_table && imp < xb_imp_table + xb_imp_count) {
            InterlockedIncrement(&s_imp_calls[imp - xb_imp_table]);
            s_imp_last[imp - xb_imp_table] = r3;
        }
    } else {
        u32 r12 = 0, next = thunks < 32u ? thunk_target(target, args, &r3, &r12) : 0;
        if (next && next != target) {
            s_depth--;
            tc_sp = saved;
            return call_thunk(next, args, thunks, r3, r12);
        }
        char d[160];
        sprintf_s(d, sizeof d, "r3=%llx r4=%llx r5=%llx r6=%llx", args->r[0], args->r[1], args->r[2], args->r[3]);
        xb_stop("missing_function", d, target);
    }
    s_depth--;
    s_last_r = r3;
    s_last_f = f1;
    tc_sp = saved;
    return r3;
}
#include "xb_eh.h"    /* the game's C++ throw and catch: xb_eh_slot, xb_eh_landed, xb_eh_sp, xb_eh_raise */

u64 tc_call(u32 target, const TcArgs *args)
{
    return call_traced(target, args, NULL);
}

/* Build time resolves the slot, so calling through it still honours a replaced
 * thunk and takes the same trace, profiling, suspension and unwinding path. */
u64 xb_tc_call_slot(unsigned slot, const TcArgs *args)
{
    const XbFn *fn = &xb_fn_table[slot];
    return call_traced(fn->addr, args, fn);
}

f64 xb_tc_callf_slot(unsigned slot, const TcArgs *args)
{
    (void)xb_tc_call_slot(slot, args);
    return s_last_f;
}

f64 tc_callf(u32 target, const TcArgs *args)
{
    (void)tc_call(target, args);
    return s_last_f;
}

u64 tc_lastr(void) { return s_last_r; }
f64 tc_lastf(void) { return s_last_f; }

/* The guest function a thread started in (the bottom of its call stack), for XB_WAIT_STATS (xb_wait_stats.h): this thread's, and a host thread
 * id's (a critical section's owner). 0 when the thread has made no guest call or is not listed */
u32 xb_thread_entry(void)
{
    return s_depth ? s_stack[0] : 0;
}

u32 xb_thread_entry_of(unsigned long tid)
{
    long k, n = s_thread_n < 64 ? s_thread_n : 64;
    for (k = 0; k < n; k++)
        if (s_threads[k].id == tid && s_threads[k].stack && *s_threads[k].depth) return s_threads[k].stack[0];
    return 0;
}
