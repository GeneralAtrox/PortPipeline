/* Check the CD command and its next periodic position report on a two-track disc.
 * Nearest existing: test_scu_dsp.c isolates another device on the same bus. */
#include <assert.h>
#include <stdio.h>
#include "sat_cdbuf.c"
#include "sat_cd.c"

static const SatTrack tracks[] = {{0x41, 150}, {1, 0x44c43}};
const SatTrack *sat_disc_track(u32 n) { return n && n <= 2 ? &tracks[n - 1] : NULL; }
u32 sat_disc_ntracks(void) { return 2; }
u32 sat_disc_leadout(void) { return 0x48000; }
int sat_disc_present(void) { return 1; }
int sat_disc_read(u32 a, u8 *b) { (void)a; (void)b; assert(0); return 0; }
int sat_disc_root(SatFile *f) { (void)f; assert(0); return 0; }
int sat_disc_dir(u32 a, u32 b, SatFile *f, int n) { (void)a; (void)b; (void)f; (void)n; assert(0); return 0; }
void sat_cdda_flush(void) {}
u32 sat_vblank_count(void) { return 0; }
long long sat_sys_qpc(void) { return 0; }
int port_option_find(const char *name) { (void)name; return -1; }
int port_option_at(int i) { (void)i; return 0; }
void port_log(const char *fmt, ...) { (void)fmt; }

static void check_seek(u32 target, u32 track, u32 fad)
{
    g_cr[0] = (u16)(0x1100u | (target >> 16));
    g_cr[1] = (u16)target;
    g_cr[2] = g_cr[3] = 0;
    assert(command() == 0);
    assert(!g_playing && g_cr[0] == 0x0100);
    status_regs();
    assert(g_cr[0] == 0x2100 && (g_cr[1] & 255u) == track);
    assert((((u32)g_cr[2] & 255u) << 16 | g_cr[3]) == fad);
}

int main(void)
{
    check_seek(0x841c8e, 1, 0x41c8e);
    check_seek(0x0200, 2, tracks[1].fad);
    check_seek(0xffffff, 2, tracks[1].fad);
    check_seek(0x0301, 2, tracks[1].fad);
    check_seek(0x0101, 1, tracks[0].fad);
    puts("PASS CD seek by track, FAD, pause, missing track and periodic status");
    return 0;
}

/* Inert dependencies of the rest of the CD device. */
void sat_map(u32 lo, u32 hi, const char *name, SatRead rd, SatWrite wr)
{
    (void)lo; (void)hi; (void)name; (void)rd; (void)wr; assert(0);
}
void sat_st(SatSt *io, void *p, u32 n) { (void)io; (void)p; (void)n; assert(0); }
int sat_st_loading(const SatSt *io) { (void)io; return 0; }
int sat_disc_open(const char *cue) { (void)cue; assert(0); return 1; }
void sat_idle_ask(void) {}
u32 sat_sys_hz(void) { return 60; }
int sat_sys_virtual(void) { return 1; }
u64 sat_clock_ticks(u32 rate) { (void)rate; return 0; }
long long sat_sys_qpf(void) { return 1; }
void sat_sys_hold(long long began, unsigned ms) { (void)began; (void)ms; assert(0); }
int sat_sys_det(void) { return 1; }
int sat_sys_fast(void) { return 1; }
int sat_video_picture(void) { return 0; }
u32 session_clock(int kind, u32 value, u32 def) { (void)kind; (void)def; return value; }
int session_clock_replay(int kind) { (void)kind; return 0; }
