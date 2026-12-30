/* /DGEN_NATIVE_CHECK: every device-free piece of native C is undone and run again by the interpreter, and any register,
 * flag, clock or byte of work RAM that differs ends the program with code 14 and the place. Slow, for authoring only.
 *
 * Nearest existing: tests/test_native_c.py - it compares whole fields, which shows that a routine is wrong, not where. */
static M68k check_cpu, check_mine;
static u8 check_ram[65536], check_was[65536];
static int check_on;
static u32 check_runs;

static void check_open(void)
{
    check_cpu = m68k;
    memcpy(check_ram, ram, sizeof check_ram);
    check_on = 1;
}

static void check_drop(void) { check_on = 0; }

static int check_first; /* the first time that the original stands there is the end */

static void check_close(u32 to)
{
    if (!check_on) return;
    check_on = 0;
    ++check_runs;
    m68k.pc = to & 0xffffff;
    check_mine = m68k;
    memcpy(check_was, ram, sizeof check_was);
    m68k = check_cpu;
    memcpy(ram, check_ram, sizeof check_ram);
    u32 used = check_mine.cyc - check_cpu.cyc;
    do interpret(m_fetch());
    while (check_first ? (m68k.pc != check_mine.pc || m68k.a[7] != check_mine.a[7]) && m68k.cyc - check_cpu.cyc < 200000 :
           m68k.cyc - check_cpu.cyc < used || /* a run may pass its end on the way, or start there */
           ((m68k.pc != check_mine.pc || m68k.a[7] != check_mine.a[7]) && m68k.cyc - check_cpu.cyc <= used + 400));
    m68k.pc &= 0xffffff;
    int bad = m68k.pc != check_mine.pc || m68k.cyc != check_mine.cyc || m68k.sr != check_mine.sr;
    for (int i = 0; i < 8; ++i) bad |= m68k.d[i] != check_mine.d[i] || m68k.a[i] != check_mine.a[i];
    int at = 0;
    while (at < 65536 && ram[at] == check_was[at]) ++at;
    if (!bad && at == 65536) return;
    fprintf(stderr, "native_check: %06x..%06x (run %u) cycles %u, native %u; pc %06x sr %04x, native %04x\n", check_cpu.pc,
            check_mine.pc, check_runs, m68k.cyc - check_cpu.cyc, used, m68k.pc, m68k.sr, check_mine.sr);
    for (int i = 0; i < 16; ++i) {
        u32 want = i < 8 ? m68k.d[i] : m68k.a[i-8], got = i < 8 ? check_mine.d[i] : check_mine.a[i-8];
        if (want != got) fprintf(stderr, "  %c%d %08x, native %08x\n", i < 8 ? 'd' : 'a', i & 7, want, got);
    }
    if (at < 65536) fprintf(stderr, "  ram %04x %02x, native %02x\n", at, ram[at], check_was[at]);
    native_stop("native C differs from the original", 14);
}

static void check_piece(u32 to)
{
    if (native_hurry) { check_drop(); return; } /* not what the original does */
    check_first = 1;
    check_close(to);
    check_first = 0;
}
