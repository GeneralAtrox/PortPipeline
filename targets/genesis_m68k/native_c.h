/* Compiled native routines in the scheduler (gen_native_c.py emits the rows). The dispatch switch calls gen_native_call
 * at a routine's entry. Nothing is searched, hooked or patched, and a build without a package has none of this.
 *
 * A routine is many clocks long, so an interrupt, or the end of the field where pads, states and pictures are taken, can
 * fall inside it. Then the entry declines and the interpreter runs the original from ROM up to its return, exactly as
 * without native C. Otherwise the body runs at once and its whole budget is charged. The scheduler then steps through the
 * scanlines it covered.
 *
 * A routine marked SYMBOL_NONLEAF calls the guest or stands still for devices: native_nest.h has its half.
 *
 * Nearest existing: timing.h - it schedules one instruction at a time against the current line only. */
#undef port_log
#ifdef GEN_HOST
#include "console.h"
#else
#define port_log printf
#endif
#include "gen_inline_mem.h"

typedef struct {
    u32 pc, end, low, high; /* [pc, end) in ROM, the bounds of its clocks */
    int defer, device, nonleaf, loops;
    void (*fn)(void);
    const char *name;
} GenNativeFn;
typedef struct { u32 pc, end; } GenNativeSpan;
#include <native_table.inc>

/* The clocks of the routine that is running, and of its current guarded run of instructions (native_nest.h). */
static struct NativeOwn { u32 paid, group, limit; int split, left, declined; } native_own;
static int native_hurry, native_took; /* native_piece.h */
static u32 hurry_rest;
static u32 hurried(u32 clocks);
static int piece_body(u32 i);
static u32 native_calls[GEN_NATIVE_C], native_declined[GEN_NATIVE_C], native_split, native_nested, native_active;
/* A declined routine that is still running: its stack and return address. A branch back to its own entry is not a call. */
static struct { u32 sp, ret; } native_guest[GEN_NATIVE_C];

void gen_native_charge(u32 clocks)
{
    native_own.paid += clocks;
    native_own.group += clocks;
    m68k.cyc += native_hurry ? hurried(clocks) : clocks;
}

static u32 native_top(void)
{
    u32 v = 0;
    for (unsigned i = 0; i < 4; ++i) v = v << 8 | ram[(m68k.a[7] + i) & 65535];
    return v;
}

/* The clock at the start of the line k after this one. remainder is the phase left by this line. */
static u32 native_line(unsigned k)
{
    return line_start + (k ? line_cycles + (remainder + (k-1)*3420)/7 : 0);
}

/* Clocks until an interrupt could be taken or the field ends. The caller is at an instruction boundary with every
   interrupt already due serviced or masked. */
static u32 native_window(void)
{
    unsigned mask = (m68k.sr >> 8) & 7;
    if (sampled_hint) return 0;
    u32 end = native_line(total_lines() - line);
    if ((regs[1] & 32) && mask < 6) {
        u32 due = end;
        if (line < active_lines) due = native_line(active_lines - line) + vint_cycle();
        else if (vint_due) due = line_start + vint_due;
        if ((s32)(due - end) < 0) end = due;
    }
    if ((regs[0] & 16) && mask < 4 && line + 1 + hcount < active_lines) {
        u32 due = native_line(1 + hcount);
        if ((s32)(due - end) < 0) end = due;
    }
    return (s32)(end - m68k.cyc) > 0 ? end - m68k.cyc : 0;
}

/* The most a routine can take on the clock. The sound CPU steals a clock per banked read, at most one every seven of
   its 228 clocks a line. */
static u32 native_span(u32 clocks)
{
#ifdef GEN_AUDIO
    return clocks + (clocks/488 + 1)*33;
#else
    return clocks;
#endif
}

static void native_stop(const char *why, int code)
{
#ifdef GEN_HOST
    port_exit(why, code);
#else
    fprintf(stderr, "%s\n", why);
    exit(code);
#endif
}

static void native_fail(const GenNativeFn *f)
{
    fprintf(stderr, "native_c: %s charged %u clocks, outside %u..%u\n", f->name, native_own.paid, f->low, f->high);
    native_stop("a native routine broke its cycle budget", 13);
}

/* The instruction boundary whose line events and interrupts are already done, so that none is done twice. */
static u32 settled_cyc, settled_pc = 1;
static int restored;
static void native_settle(void) { settled_cyc = m68k.cyc; settled_pc = m68k.pc; }
static int native_settled(void) { return m68k.cyc == settled_cyc && m68k.pc == settled_pc; }
static int native_rewound(void) { int was = restored; restored = 0; return was; }
static void native_body(u32 i);
#ifdef GEN_NATIVE_CHECK
#include "native_check.h"
#else
#define check_open() ((void)0)
#define check_close(to) ((void)0)
#define check_drop() ((void)0)
#define check_piece(to) ((void)0)
#endif

u32 gen_package[1024];
void gen_decline(void) { native_own.declined = 1; }

/* The interpreter runs the original this once. 0, for the dispatch switch */
static int native_decline(u32 i)
{
    native_guest[i].sp = m68k.a[7];
    native_guest[i].ret = native_top();
    native_active++;
    native_declined[i]++;
    return 0;
}

static int native_enter(u32 i)
{
    const GenNativeFn *f = &gen_native_fns[i];
    u32 sp = m68k.a[7], pc = m68k.pc;
    if ((sp & 0xffffff) < 0xe00000) return 0; /* a guest that has crashed: C would take its stack for work RAM */
    if (f->nonleaf == 2) return piece_body(i);
    if (f->nonleaf) {
        native_body(i);
        return 1;
    }
    if (!f->defer) {
        if (native_guest[i].sp) {
            if (sp < native_guest[i].sp || (sp == native_guest[i].sp && native_top() == native_guest[i].ret)) return 0;
            native_guest[i].sp = 0;
            native_active--;
        }
        u32 room = native_window();
        if (f->device && room > gen_event_cyc - m68k.cyc) room = gen_event_cyc - m68k.cyc;
        if (native_span(f->high) > room) return native_decline(i);
    }
    if (!f->defer && !f->device) check_open();
    native_own = (struct NativeOwn){0};
    f->fn();
    if (native_own.declined) {
        check_drop();
        return native_decline(i);
    }
    if (f->low == f->high && native_own.paid < f->low) gen_native_charge(f->low - native_own.paid);
    if (native_own.paid < f->low || native_own.paid > f->high) native_fail(f);
    if (m68k.pc == pc) {
        m68k.pc = native_top();
        m68k.a[7] += 4;
    }
    check_close(m68k.pc);
    native_calls[i]++;
    return 1;
}

/* native_took: the clock of what ran is settled, whatever ran inside */
int gen_native_call(u32 i) { return native_took = native_enter(i); }

/* After an interpreted instruction: a routine that popped its return address is over. Its RTS left the dispatch table
   with it, so it always comes through here. */
static void native_leave(void)
{
    for (unsigned i = 0; i < GEN_NATIVE_C; ++i)
        if (native_guest[i].sp && (s32)(m68k.a[7] - native_guest[i].sp) > 0) {
            native_guest[i].sp = 0;
            native_active--;
        }
}

int gen_native_owns(u32 pc)
{
    for (unsigned i = 0; i < sizeof gen_native_spans / sizeof gen_native_spans[0]; ++i)
        if (pc >= gen_native_spans[i].pc && pc < gen_native_spans[i].end) return 1;
    return 0;
}

/* Before the first guest instruction. */
static void native_start(void)
{
#ifndef GEN_HOST
#define gen_hook_count 0u
#endif
    port_log("native_c: %u compiled native functions, hook_count %u\n", (unsigned)GEN_NATIVE_C, (unsigned)gen_hook_count);
    gen_native_on_init();
}

#ifdef GEN_HOST
/* After a state or rewind put the machine back. NULL: the state was made without native C. */
static void native_restored(const u8 *guest)
{
    if (guest) memcpy(native_guest, guest, sizeof native_guest);
    else memset(native_guest, 0, sizeof native_guest);
    native_active = 0;
    for (unsigned i = 0; i < GEN_NATIVE_C; ++i) native_active += native_guest[i].sp != 0;
    settled_pc = 1;
    native_hurry = 0;
    restored = 1;
    gen_native_on_reset();
}
#endif

void gen_native_report(void)
{
    u32 calls = 0, declined = 0;
    for (unsigned i = 0; i < GEN_NATIVE_C; ++i) calls += native_calls[i], declined += native_declined[i];
    if (native_nested || native_split)
        port_log("native_c: %u guest calls from native code, %u runs interpreted\n", native_nested, native_split);
    for (unsigned i = 0; i < GEN_NATIVE_C; ++i)
        port_log("native_c:   %s %u/%u\n", gen_native_fns[i].name, native_calls[i], native_declined[i]);
    port_log("native_c: %u calls, %u interpreted across an interrupt or field end\n", calls, declined);
}

#ifndef GEN_HOST /* no shared host, so no wide picture: storage for a package that has one, always at 4:3 */
#undef gen_hook_count
#include "gen_hook.h"
GenWideState gen_wide, gen_pending;
GenWideView gen_view;
GenWideLatch gen_next_view;
const u8 *gen_extra_art[48];
u32 (*gen_side_tile)(int plane, int x, int y, u32 original);
void (*gen_wide_prepare)(const u8 *vsram);
const GenWideKeep *gen_wide_keep;
int (*gen_border)(GenBorderRow *rows, const u8 *vsram);
float port_widescreen(void) { return 1.0f; }
#endif
