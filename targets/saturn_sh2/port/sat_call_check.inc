/* Interpreter equivalence checks, included by sat_call.c after run_frame. */
/* --fallback check: a test of the SH-2 interpreter against translated C. The first three calls of each translated function
 * (one at a time, never nested) run twice from the same state: the translated C (the run the game keeps) and the
 * interpreter on the guest code in RAM (sat_interp_pure: work RAM only). r8..r14 and work RAM outside the call's stack
 * window must agree (r0 is logged apart: a function with no result hands back whatever r0 held). A call during which the
 * other CPU ran, an interrupt came or a vertical blank passed, and a run that reached hardware or a BIOS service, are not
 * comparable and only counted. */
/* A check is open from its translated run's start until it ends or something makes it not comparable (a CPU switch, an
 * interrupt, a vertical blank). Only an open one stops calls inside it being checked: the first checked call is often one
 * that never returns (a game's main loop), and blocking every call under it compared 0 calls in Dragon Force's runs. A
 * call checked inside a dead one takes the snapshots over; the dead one sees its generation gone and counts as moved. */
static u32 g_ck_gen, g_ck_open, g_ck_sw, g_ck_vb;
static int check_busy(void);
static u32 g_ck_same, g_ck_diff, g_ck_hw, g_ck_moved, g_ck_r0;
static u8 *g_ck[4];
static unsigned long long g_binding_checks;

static void check_binding(u32 target, const SatFn *bound)
{
    if (find(target) != bound) {
        port_log("direct_call: binding disagrees with lookup for %08x\n", target);
        port_exit("direct_call dispatch mismatch", 1);
    }
    g_binding_checks++;
}

static int check_want(u32 addr)
{
    enum { N = 1 << 15 };
    static u32 *keys;
    static u8 *cnt;
    if (!keys) {
        keys = (u32 *)calloc(N, sizeof *keys);
        if (!keys) return 0;
        cnt = (u8 *)calloc(N, 1);
    }
    if (!cnt) return 0;
    for (u32 i = 0, h = ((addr >> 1) * 2654435761u) >> 17; i < N; i++, h = (h + 1u) & (N - 1u)) {
        if (keys[h] == addr) return cnt[h] < 3u ? (cnt[h]++, 1) : 0;
        if (!keys[h]) return keys[h] = addr, cnt[h] = 1, 1;
    }
    return 0;
}

/* bytes of one work RAM that differ outside [lo, hi); *first: the lowest such address */
static u32 ram_diff(const u8 *x, const u8 *y, u32 base, u32 lo, u32 hi, u32 *first)
{
    u32 n = 0;
    for (u32 o = 0; o < SAT_WRAM_SIZE; o += 4096u) {
        if (!memcmp(x + o, y + o, 4096u)) continue;
        for (u32 k = o; k < o + 4096u; k++)
            if (x[k] != y[k] && !(base + k >= lo && base + k < hi) && !n++) *first = base + k;
    }
    return n;
}

static u32 run_frame(const SatFn *f, u32 top, const TcArgs *a, int stack_args);
static u32 check_call(const SatFn *f, u32 top, const TcArgs *a)
{
    SatCpu *c = cur;
    static SatCpu c0, c1; /* one open check at a time (check_busy) */
    TcArgs a0 = *a;
    u8 *h = sat_ram_h(), *l = sat_ram_l();
    u32 e0 = sat_entry_sp, sw = g_switches, vb = sat_vblank_count(), e1, r, ri, nh, nl, fh = 0, fl = 0;
    int ok;
    for (int i = 0; i < 4; i++) {
        if (!g_ck[i]) g_ck[i] = (u8 *)malloc(SAT_WRAM_SIZE);
        if (!g_ck[i]) return run_frame(f, top, a, 1);
    }
    u32 gen = ++g_ck_gen;
    c0 = *c;
    memcpy(g_ck[0], h, SAT_WRAM_SIZE), memcpy(g_ck[1], l, SAT_WRAM_SIZE);
    g_ck_open = gen, g_ck_sw = sw, g_ck_vb = vb;
    r = run_frame(f, top, a, 1);
    if (g_ck_open == gen) g_ck_open = 0;
    if (gen != g_ck_gen || cur != c || g_switches != sw || sat_vblank_count() != vb || c->popped[c->depth]) {
        g_ck_moved++;
        return r;
    }
    c1 = *c, e1 = sat_entry_sp;
    memcpy(g_ck[2], h, SAT_WRAM_SIZE), memcpy(g_ck[3], l, SAT_WRAM_SIZE);
    memcpy(h, g_ck[0], SAT_WRAM_SIZE), memcpy(l, g_ck[1], SAT_WRAM_SIZE), sat_wram_epoch++;
    *c = c0, sat_entry_sp = e0;
    ri = sat_interp_pure(f->addr, top, &a0, &ok);
    if (!ok) g_ck_hw++;
    else {
        u32 rd = 0;
        for (int k = 8; k < 15; k++)
            if (c->r[k] != c1.r[k]) rd |= 1u << (k - 8);
        nh = ram_diff(h, g_ck[2], SAT_WRAM_H_BASE, top - 0x4000u, top + 32u, &fh);
        nl = ram_diff(l, g_ck[3], SAT_WRAM_L_BASE, top - 0x4000u, top + 32u, &fl);
        if (!rd && !nh && !nl) {
            g_ck_same++;
            if (ri != r && g_ck_r0++ < 40) port_log("fallback check: %08x hands back r0 %08x translated, %08x interpreted (memory and r8..r14 agree)\n", f->addr, r, ri);
        } else if (g_ck_diff++ < 200) {
            u32 at = nh ? fh : fl, o = at - (nh ? SAT_WRAM_H_BASE : SAT_WRAM_L_BASE);
            port_log("FALLBACK CHECK DIFF %08x (entry sp %08x): r0 %08x translated, %08x interpreted; r8..r14 differ %02x (r8 %08x/%08x); "
                     "%u byte(s) of work RAM differ, first %08x: %02x translated, %02x interpreted\n",
                     f->addr, top, r, ri, rd, c1.r[8], c->r[8], nh + nl, nh + nl ? at : 0u, nh + nl ? (nh ? g_ck[2] : g_ck[3])[o] : 0u,
                     nh + nl ? (nh ? h : l)[o] : 0u);
        }
    }
    memcpy(h, g_ck[2], SAT_WRAM_SIZE), memcpy(l, g_ck[3], SAT_WRAM_SIZE), sat_wram_epoch++;
    *c = c1, sat_entry_sp = e1;
    return r;
}

static int check_busy(void) { return g_ck_open && g_ck_sw == g_switches && g_ck_vb == sat_vblank_count(); }

void sat_check_counts(u32 n[5]) { n[0] = g_ck_same, n[1] = g_ck_diff, n[2] = g_ck_hw, n[3] = g_ck_moved, n[4] = g_ck_r0; }
void sat_check_report(void)
{
    if (g_binding_checks) port_log("direct_call: %llu bindings agreed with ordinary lookup\n", g_binding_checks);
    port_log("fallback check: %u call(s) compared: %u agree (%u of them with another r0), %u DIFFER; not comparable: %u reached hardware or a BIOS "
             "service, %u had the other CPU, an interrupt or a vertical blank inside\n",
             g_ck_same + g_ck_diff, g_ck_same, g_ck_r0, g_ck_diff, g_ck_hw, g_ck_moved);
}
