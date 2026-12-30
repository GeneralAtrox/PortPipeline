/* The third kind of native C (native_c.h has the leaf, native_nest.h the non-leaf): a body marked SYMBOL_PIECES. It runs
 * freely from its entry to its next call of the guest, or to its end. Only there the kit asks whether an interrupt or
 * the field's end was due on the way. If so the piece is undone, and the interpreter runs the original from the piece's
 * first instruction to the routine's return. So the body needs no address but those of its calls, and at the console's
 * own rate the machine is the original's at each of them.
 *
 * gen_hurry is for a package that simulates faster than the console did. Its main loop then does something else than the
 * original, so nothing of a pass may be left to the original's code. The guest's clock runs at a 64th from
 * gen_hurry(1) to gen_hurry(0), and it does not pass the end of a field: a state is never made inside a pass.
 *
 * Nearest existing: native_nest.h - its bodies name the original's address at every run, and take interrupts there. */
enum { UNDO_SIZE = 65536, HURRY_SHIFT = 6, HURRY_LONGEST = 400, HURRY_PATIENCE = 40000000 };
static struct {
    M68k cpu; /* at the piece's first instruction */
    u32 entry, n;
    jmp_buf *drop;
    int on;
} piece;
static struct { u32 at, old; int size; } undo[UNDO_SIZE];
static u32 hurry_held;

/* The piece never was: the interpreter runs the routine's rest from the piece's first instruction. */
static _Noreturn void piece_drop(void)
{
    piece.on = 0;
    check_drop();
    while (piece.n) {
        --piece.n;
        gen_store(undo[piece.n].at, undo[piece.n].size, undo[piece.n].old);
    }
    m68k = piece.cpu;
    native_split++;
    u32 pc = m68k.pc & 0xffffff;
    if (!visited[pc/2]) gen_record(pc); /* its boundary is done, and an entry here must not start the C again */
    steps++;
    interpret(m_fetch());
    if (native_active) native_leave();
    longjmp(*piece.drop, 1);
}

/* So many stores never fit before the next interrupt (the console needs 8 clocks for one), so the piece ends there. */
void gen_piece_store(u32 a, int size, u32 value)
{
    if ((a & 0xffffff) < 0x200000) return; /* through an empty pointer: the cartridge does not change */
    if (piece.on && !native_hurry) {
        if (piece.n == UNDO_SIZE) piece_drop();
        undo[piece.n].at = a;
        undo[piece.n].size = size;
        undo[piece.n++].old = gen_load(a | 0xff0000, size);
    }
    gen_store(a, size, value);
}

static void piece_open(void)
{
    piece.cpu = m68k;
    piece.n = 0;
    piece.on = 1;
    check_open();
}

static u32 piece_room(void)
{
    u32 now = m68k.cyc;
    m68k.cyc = piece.cpu.cyc;
    u32 room = native_window();
    m68k.cyc = now;
    return room;
}

/* The guest stands at `to` now, or the piece never was and the body is dropped. */
static void piece_close(u32 to)
{
    piece.on = 0;
    if (native_hurry || native_span(m68k.cyc - piece.cpu.cyc) <= piece_room()) {
        check_piece(to);
        m68k.pc = to & 0xffffff;
        return;
    }
    piece_drop();
}

/* The JSR or BSR at site, its clocks and all the subroutine does. */
void gen_piece_call(u32 site, u32 target)
{
    u32 entry = piece.entry, sp = m68k.a[7], bytes;
    jmp_buf *drop = piece.drop;
    gen_native_charge(native_call_clocks(site, target, &bytes));
    m68k.a[7] = sp - 4;
    gen_piece_store(m68k.a[7], 4, site + bytes);
    piece_close(target);
    native_nested++;
    native_run(site + bytes, sp);
    piece.entry = entry;
    piece.drop = drop;
    piece_open();
    m68k.pc = entry; /* what the body tells its entries apart by */
}

static int piece_body(u32 i)
{
    const GenNativeFn *f = &gen_native_fns[i];
    jmp_buf here, *outer = piece.drop;
    native_own = (struct NativeOwn){0};
    native_calls[i]++;
    piece.entry = m68k.pc;
    if (!setjmp(here)) {
        piece.drop = &here;
        piece_open();
        f->fn();
        u32 to = m68k.pc;
        if (to == piece.entry) {
            to = native_top();
            m68k.a[7] += 4;
        }
        piece_close(to);
        if (!native_hurry && (native_own.paid < f->low || native_own.paid > f->high)) native_fail(f);
    } else native_declined[i]++;
    piece.drop = outer;
    return 1;
}

void gen_hurry(int on)
{
    native_hurry = on;
    hurry_rest = hurry_held = 0;
}
int gen_hurried(void) { return native_hurry; }

/* The clock after some clocks of a hurried pass. A pass that never ends is let go in time. */
static u32 hurried(u32 clocks)
{
    hurry_rest += clocks;
    u32 passed = hurry_rest >> HURRY_SHIFT, end = line_start + line_cycles;
    hurry_rest &= (1u << HURRY_SHIFT) - 1;
    if (line + 1 < total_lines() || (s32)(m68k.cyc + passed - end) < 0 || hurry_held > HURRY_PATIENCE) return passed;
    hurry_held += clocks;
    return (s32)(end - 1 - m68k.cyc) > 0 ? end - 1 - m68k.cyc : 0;
}

/* An instruction of the guest in a hurried pass, begun at that clock. A transfer keeps its own time. */
static void hurry_instruction(u32 began)
{
    u32 clocks = m68k.cyc - began;
    if (clocks > HURRY_LONGEST || (m68k.sr >> 8 & 7) > 3) return;
    m68k.cyc = began;
    m68k.cyc += hurried(clocks);
}
