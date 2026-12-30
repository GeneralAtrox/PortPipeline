/* Exercise the very same frame writes as a translated TRAPA. Compile alone
 * with assertions enabled and the same include paths as the port.
 * Nearest existing: test_scu_dsp.c uses the same isolated bus for the DSP. */
#include <assert.h>
#include <stdio.h>
#include "sat_interp.c"

/* The interpreter now also links the overlay and parked slave paths. */
int sat_body_nest;
const SatGameHooks sat_game_table = {0};
int sat_slave_polling(void) { return 0; }
void sat_slave_finish_poll(void) { assert(0); }
void sat_slave_poll_reset(void) { assert(0); }
void sat_vblank_wait(void) { assert(0); }
u32 sat_ovl_call(u32 t, const TcArgs *a, u32 sp)
{ (void)t; (void)a; (void)sp; assert(0); return 0; }

static u32 vector, pushed[2], reads, stores;
static SatCpu cpu;
u8 sat_wram_h[SAT_WRAM_SIZE], sat_wram_l[SAT_WRAM_SIZE];
static u8 *const code = sat_wram_l;
SatCpu g_cpu[2];
u32 sat_ret, sat_entry_sp, sat_ist[2][SAT_IST_MAX], sat_interp_depth[2];
int sat_ist_n[2], sat_ist_base[2];
int sat_cpu_id(void) { return 0; }
u32 sat_pr_in(void) { return 0x200400u; }
void sh4_ldc_sr(u32 value) { cpu.sr = value; }
void port_log(const char *fmt, ...) { (void)fmt; }
void port_exit(const char *why, int rc) { (void)why; (void)rc; assert(0); }
void tc_spin(void) { assert(0); }
void sat_pr_popped(void) { assert(0); }
void sat_where(void) { assert(0); }
void sat_busy_poll(void) { assert(0); }
void sat_check_report(void) { assert(0); }
void sat_trace_icall(u32 tgt, u32 sp) { (void)tgt; (void)sp; assert(0); }
void sat_st(SatSt *io, void *p, u32 n) { (void)io; (void)p; (void)n; assert(0); }
int sat_fn_resident(const SatFn *f) { (void)f; assert(0); return 0; }
const SatFn *sat_find_fn(u32 a) { (void)a; assert(0); return NULL; }
SatNative sat_bios_native(u32 a) { (void)a; assert(0); return NULL; }
u32 sat_fn_frame(u32 a) { (void)a; assert(0); return 0; }
u32 tc_call(u32 target, const TcArgs *a) { (void)target; (void)a; assert(0); return 0; }
u32 tc_call_sp(u32 target, const TcArgs *a, u32 sp) { (void)sp; return tc_call(target, a); }
u8 rd8(u32 a) { (void)a; assert(0); return 0; }
u16 rd16(u32 a) { (void)a; assert(0); return 0; }
void wr8(u32 a, u8 v) { (void)a; (void)v; assert(0); }
void wr16(u32 a, u16 v) { (void)a; (void)v; assert(0); }
SatCpu *sat_cpu_cur(void) { return &cpu; }
u8 *sat_ram_l(void) { return code; }
u8 *sat_ram_h(void) { assert(0); return NULL; }
u32 sat_peek32(u32 a) { assert(a >= g_vbr && a < g_vbr + 1024u); return vector; }
u32 rd32(u32 a)
{
    if (a == 0x200ff8u) return pushed[1];
    if (a == 0x200ffcu) return pushed[0];
    reads++;
    return sat_peek32(a);
}
void wr32(u32 a, u32 v)
{
    assert(a == 0x200ffcu - stores * 4u && stores < 2);
    pushed[stores++] = v;
}

int main(void)
{
    const u32 sp = 0x201000u, pc = 0x200234u, sr = 0x3f3u;
    for (int bank = 0; bank < 2; bank++) {
        g_vbr = SAT_WRAM_H_BASE + (u32)bank * 1024u;
        for (u32 v = 0; v <= 255u; v++) {
            const int bios = v >= 32u && v < 64u;
            reads = stores = 0;
            vector = 0;
            assert(sat_default_trapa(v, pc, sp, sr) == bios);
            assert(reads == (u32)bios && stores == 2u * (u32)bios);
            if (bios) assert(pushed[0] == sr && pushed[1] == pc + 2u);
            vector = 0x200040u;
            reads = stores = 0;
            assert(!sat_default_trapa(v, pc, sp, sr));
            assert(!stores && !reads);
        }
    }
    g_vbr = SAT_WRAM_L_BASE;
    vector = 0;
    assert(!sat_default_trapa(33, pc, sp, sr) && !stores);
    /* Installed handler increments r0, then r1 in the RTE slot. The
     * interrupted code increments r0 again and returns to its original PR. */
    {
        u32 regs[16] = { 10, 20 };
        const u8 caller[] = { 0xc3, 0x21, 0x70, 2, 0, 11, 0, 9 };
        const u8 handler[] = { 0x70, 1, 0, 0x2b, 0x71, 1 };
        memcpy(code + 0x234, caller, sizeof caller);
        memcpy(code + 0x40, handler, sizeof handler);
        g_vbr = SAT_WRAM_H_BASE;
        vector = 0x200040u;
        regs[15] = sp;
        assert(sat_resume_sh2(pc, sr, sat_pr_in(), 0, 0, regs) == 13);
        assert(cpu.r[1] == 21 && cpu.sr == sr && cpu.sp == sp);
        assert(reads == 1 && stores == 2 && pushed[0] == sr && pushed[1] == pc + 2u);
        assert(g_nfb == 1 && g_interpreted > 0 && !g_past && !g_faults);
    }
    puts("PASS TRAPA vectors, custom handlers, VBR, frame order, SR and PC+2");
    return 0;
}
