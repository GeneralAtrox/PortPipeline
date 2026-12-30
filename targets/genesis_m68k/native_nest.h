/* The non-leaf half of native_c.h: a routine whose C calls guest subroutines, waits, or outlives a field. The guest's
 * registers and memory are always the truth. Between two calls of this file the C holds nothing of its own, so:
 *   gen_sync   ends the instruction before pc: scanlines, interrupts and presented fields due there happen inside it
 *   gen_run    asks for a run of instructions [from, to) with no device in it. If no interrupt or field end can fall
 *              inside, the C does it. If one can, the original runs to `to` and the C skips it: 0 comes back
 *   gen_call   runs the JSR or BSR at m68k.pc and the whole subroutine through schedule(), whatever that is made of
 * A state made at a field end inside any of them is an ordinary one. One loaded there, or a guest that drops the
 * routine's stack, leaves no use for the C frames: they are dropped with one jump to run_fields, which goes on from the
 * machine as it stands, interpreting what is left of the original until its next entry.
 *
 * Nearest existing: native_c.h - its routines finish before anything else can happen, and call nothing. */
#include <setjmp.h>
enum { ONE_INSTRUCTION = 180, DEEPEST = 64 }; /* clocks of the longest one a body may do on its own, C frames */
static jmp_buf run_base;
static int run_end, native_depth;

static int run_fields(void)
{
    if (!setjmp(run_base)) run_end = RUN_RESTORED;
    native_depth = native_hurry = 0;
    while (run_end == RUN_RESTORED || run_end == RUN_LEFT) {
        if (run_end == RUN_RESTORED) field_begin();
        run_end = schedule(0, 0);
    }
    return run_end;
}

/* The run of instructions that ends here kept to its clocks, or the package is wrong. */
static void native_group(u32 limit)
{
    if (native_own.group > native_own.limit) {
        fprintf(stderr, "native_c: %u clocks charged before %06x, at most %u\n", native_own.group, m68k.pc, native_own.limit);
        native_stop("a native routine broke its cycle budget", 13);
    }
    native_own.group = 0;
    native_own.limit = limit;
}

/* The guest runs until it stands at ret with its stack at sp. */
static void native_run(u32 ret, u32 sp)
{
    struct NativeOwn own = native_own;
    if (++native_depth > DEEPEST) native_stop("native_c: guest calls nest without end", 13);
    int end = schedule(ret, sp);
    --native_depth;
    if (end != RUN_RETURNED) {
        run_end = end;
        longjmp(run_base, 1);
    }
    native_own = own;
}

void gen_sync(u32 pc)
{
    check_close(pc);
    m68k.pc = pc;
    native_group(ONE_INSTRUCTION);
    native_run(pc, m68k.a[7]);
}

int gen_run(u32 from, u32 to, u32 clocks)
{
    gen_sync(from);
    if (native_span(clocks) <= native_window()) {
        native_own.limit = clocks;
        check_open();
        return 1;
    }
    native_split++;
    native_own.split = 1;
    u32 sp = m68k.a[7], pc = m68k.pc;
    if (!visited[pc/2]) gen_record(pc); /* its boundary is done, and an entry here must not start the C again */
    steps++;
    interpret(m_fetch());
    if (native_active) native_leave();
    native_run(to, sp);
    return 0;
}

/* The clocks of the JSR or BSR at site, and its length */
static u32 native_call_clocks(u32 site, u32 target, u32 *size)
{
    u32 op = gen_load(site, 2), bytes = 2, clocks = 0, to = target;
    u32 next = site + 2 + (u32)(s32)(s16)gen_load(site + 2, 2);
    if (op >> 8 == 0x61) {
        clocks = 18;
        to = op & 255 ? site + 2 + (u32)(s32)(s8)op : next;
        bytes = op & 255 ? 2 : 4;
    } else if (op == 0x4eb9) clocks = 20, bytes = 6, to = gen_load(site + 2, 4);
    else if (op == 0x4eb8) clocks = 18, bytes = 4, to = next - site - 2;
    else if (op == 0x4eba) clocks = 18, bytes = 4, to = next;
    else if (op == 0x4ebb || (op & 0xfff8) == 0x4eb0) clocks = 22, bytes = 4;
    else if ((op & 0xfff8) == 0x4ea8) clocks = 18, bytes = 4;
    else if ((op & 0xfff8) == 0x4e90) clocks = 16;
    if (!clocks || ((to ^ target) & 0xffffff)) {
        fprintf(stderr, "native_c: no call to %06x at %06x\n", target, site);
        native_stop("a native routine calls from the wrong place", 13);
    }
    *size = bytes;
    return clocks;
}

void gen_call(u32 target)
{
    u32 site = m68k.pc & 0xffffff, sp = m68k.a[7], bytes;
    gen_sync(site);
    gen_native_charge(native_call_clocks(site, target, &bytes));
    m68k.a[7] = sp - 4;
    gen_store(m68k.a[7], 4, site + bytes);
    m68k.pc = target;
    native_nested++;
    native_run(site + bytes, sp);
    native_group(ONE_INSTRUCTION);
}

/* Leaves the routine. The clocks of the instruction that does are the body's. */
void gen_leave(u32 pc)
{
    check_close(pc);
    m68k.pc = pc;
    native_own.left = 1;
}

void gen_return(void)
{
    u32 pc = native_top();
    m68k.a[7] += 4;
    gen_leave(pc);
}

static void native_body(u32 i)
{
    const GenNativeFn *f = &gen_native_fns[i];
    native_own = (struct NativeOwn){0};
    native_own.limit = ONE_INSTRUCTION;
    native_calls[i]++;
    native_settle();
    f->fn();
    native_group(0);
    if (!native_own.left) native_stop("native_c: a non-leaf routine came back without gen_return or gen_leave", 13);
    if (!f->loops && (native_own.paid > f->high || (!native_own.split && native_own.paid < f->low))) native_fail(f);
}
