/* Included only by tc_rt.c, sharing its private register and memory state. */
/* ---------------- runner-only ---------------- */

static FILE *open_file(const char *path, const char *mode)
{
    FILE *f = NULL;
    return fopen_s(&f, path, mode) == 0 ? f : NULL;
}

static long read_into(const char *path, void *dst, long cap) /* the file's size (-1: unread), read into dst if <= cap */
{
    FILE *f = open_file(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0 || (size <= cap && fread(dst, 1, (size_t)size, f) != (size_t)size)) size = -1;
    fclose(f);
    return size;
}

int tcrt_init(const char *image, const char *code_ranges, const char *fsca_table)
{
    g_ram = lr_alloc(1); /* write-watched (tc_reset.h TCRT_WRITE_WATCH); the image read straight into g_pristine */
    g_pristine = lr_alloc(0);
    g_written = (u8 *)calloc(TCRT_RAM_SIZE / 8, 1);
    g_code = (u8 *)calloc(TCRT_RAM_SIZE / 8, 1);
    g_wlist = (u32 *)malloc(sizeof(u32) * MAX_WRITES);
    if (!g_ram || !g_pristine || !g_written || !g_code || !g_wlist) return 0;
    long size = read_into(image, g_pristine + 0x10000, (long)(TCRT_RAM_SIZE - 0x10000));
    if (size < 0 || size > (long)(TCRT_RAM_SIZE - 0x10000)) return 0;
    lr_image(0x10000u, 0x10000u + (u32)size);
    FILE *f = open_file(code_ranges, "r");
    if (!f) return 0;
    unsigned lo, hi;
    while (fscanf_s(f, "%x %x", &lo, &hi) == 2) {
        for (u32 a = lo; a < hi && a >= TCRT_RAM_BASE && a < TCRT_RAM_BASE + TCRT_RAM_SIZE; a++) {
            bit_set(g_code, a - TCRT_RAM_BASE);
        }
    }
    fclose(f);
    size = read_into(fsca_table, g_fsca, (long)sizeof g_fsca); /* straight into the table, no bounce buffer */
    if (size != (long)sizeof g_fsca) {
        fprintf(stderr, "fsca table %s: %ld bytes, not %u (both tables: python -m core.fsca)\n", fsca_table, size,
                (unsigned)sizeof g_fsca);
        return 0;
    }
    tcrt_reset();
    return 1;
}

void tcrt_reset(void)
{
    lr_restore(); /* the write bits cleared, all of RAM from the image or by list (tc_reset.h) */
    g_wcount = 0;
    g_woverflow = 0;
    tcrt_p4_reset();
    g_ncalls = 0;
    g_flag_seen = 0;
    g_cap = 0;
    g_nfaults = 0;
    g_code_read = 0;
    tcrt_fpu_reset();
    tcrt_strict_reset();
    memset(g_gs, 0, sizeof g_gs);
    memset(g_ro, 0, sizeof g_ro);
    g_t = 0;
    g_fpul = 0;
    memset(g_low, 0, sizeof g_low);
    memset(g_rets, 0, sizeof g_rets);
    memset(g_draws, 0, sizeof g_draws);
    g_retx = 0;
    g_has_retx = 0;
    tcrt_halted = 0;
    g_sr = 0;
    g_has_sr = 0;
    g_gbr = 0;
    /* FPSCR.DN=1, as the game runs (TcOracle sets FPSCR 0x00040001; TcFpu models it): denormal operands count as
     * zero (DAZ) and denormal results are flushed to zero (FTZ). FPSCR.RM=1 (line P, only when the oracle models
     * it: TcRound) rounds toward zero (RC=11). Here, not in the runner: main's frame is unchanged. */
    _mm_setcsr((_mm_getcsr() & ~0x6000u) | 0x8040u | g_mxcsr_rc);
}

void tcrt_set_fpscr(u32 fpscr)
{
    g_mxcsr_rc = (fpscr & 3u) == 1u ? 0x6000u : 0u;
}

void tcrt_poke(u32 addr, const u8 *data, u32 len)
{
    addr = tcrt_fold(addr);
    if (addr < TCRT_RAM_BASE || addr + len > TCRT_RAM_BASE + TCRT_RAM_SIZE) return;
    memcpy(g_ram + (addr - TCRT_RAM_BASE), data, len);
    lr_poked(addr - TCRT_RAM_BASE, len);
}

void tcrt_set_gs(const u32 bits[7]) { memcpy(g_gs, bits, sizeof g_gs); }

void tcrt_report_gs(FILE *out)
{
    fprintf(out, "GH");
    for (int k = 0; k < 7; k++) fprintf(out, " %08x", g_gs[k]);
    fputc('\n', out);
}

void tcrt_set_ro(const u32 r4_7[4]) { memcpy(g_ro, r4_7, sizeof g_ro); }

void tcrt_set_ro_mask(u32 mask) { g_ro_mask = mask; }

void tcrt_set_t_export(void) { g_t_export = 1; }

void tcrt_report_t(FILE *out)
{
    if (g_t_export && !tcrt_halted) fprintf(out, "RT %u\n", g_t);
}

void tcrt_set_area5(void) { g_area5 = 1; }

void tcrt_set_vram(void) { g_vram = 1; }

void tcrt_report_ro(FILE *out)
{
    if (!g_ro_mask || tcrt_halted) return;
    fprintf(out, "RO %08x %08x %08x %08x", g_ro[0], g_ro[1], g_ro[2], g_ro[3]);
    if (g_ro_mask & 0x70u) fprintf(out, " %08x %08x %08x", g_low[1], g_low[2], g_low[3]); /* r1..r3 (TcOut) */
    fputc('\n', out);
}

void tcrt_set_low(const u32 bits[4]) { memcpy(g_low, bits, sizeof g_low); }

u32 tcrt_low(int i) { return (i >= 0 && i < 4) ? g_low[i] : 0; }

void tcrt_set_retx(u32 v)
{
    g_retx = v;
    g_has_retx = 1;
}

void tcrt_set_call_returns(const u32 rets[TCRT_RETS]) { memcpy(g_rets, rets, sizeof g_rets); }

static int cmp_u32(const void *a, const void *b)
{
    u32 x = *(const u32 *)a, y = *(const u32 *)b;
    return x < y ? -1 : (x > y);
}

void tcrt_report(FILE *out, u32 r0, u32 fr0_bits)
{
    fprintf(out, "RET %08x %08x\n", r0, fr0_bits);
    if (g_has_retx) fprintf(out, "RETX %08x\n", g_retx);
    report_halt(out); /* HALT, HALT SPIN, HALT CAP n (tc_cap.h) */
    if (g_woverflow) fprintf(out, "FAULT too-many-writes\n");
    qsort(g_wlist, g_wcount, sizeof(u32), cmp_u32);
    u32 i = 0;
    while (i < g_wcount) {
        u32 start = g_wlist[i], end = start + 1;
        while (i + 1 < g_wcount && g_wlist[i + 1] == end) {
            i++;
            end++;
        }
        i++;
        u32 addr = start + TCRT_RAM_BASE;  /* all of RAM: core/compare.judged leaves out the original's own frame */
        fprintf(out, "W %08x ", addr);
        for (u32 o = start; o < end; o++) fprintf(out, "%02x", g_ram[o]);
        fputc('\n', out);
    }
    tcrt_p4_report(out);
    int fields = tcrt_fpu_state() ? LOG_FIELDS : 36;
    for (u32 c = 0; c < g_ncalls && c < MAX_CALLS; c++) {
        fprintf(out, "CALL");
        for (int k = 0; k < fields; k++) fprintf(out, " %08x", g_call_log[c][k]);
        fputc('\n', out);
    }
    if (g_ncalls > MAX_CALLS) fprintf(out, "FAULT too-many-calls\n");
    tcrt_strict_report(out); /* CS lines; XR: the exit frame of a run that returned (tc_strict.h) */
    if ((tcrt_strict_flags() & 8) && !tcrt_halted) {
        fprintf(out, "XR %08x", TCRT_SP); /* r15: the C keeps no stack pointer, its frames balance */
        for (int k = 0; k < 7; k++) fprintf(out, " %08x", g_gs[k]);
        for (int k = 12; k < 16; k++) fprintf(out, " %08x", tcrt_fr_bits(k));
        fputc('\n', out);
    }
    tcrt_report_xf(out);
    for (u32 k = 0; k < g_nfaults && k < MAX_FAULTS; k++) fprintf(out, "FAULT %s\n", g_faults[k]);
    if (g_code_read) fprintf(out, "CODEREAD %08x\n", g_code_read);
}

#include "tc_onestart.h" /* tcrt_reimage: the second image's pass in the same start (runner.c, argc 9) */
