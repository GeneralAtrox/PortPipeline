/* Link the Dreamcast kit objects with /Gy /link /OPT:REF. No device,
 * mapped guest RAM, game or window is needed by these checks. */
#include <assert.h>
#include <string.h>
#include "platform.h"
#include "dc_rate.h"
#include "dc_host.h"
#include "dc_hook.h"
#include "dc_empty_call.h"
#include "rate_options.h"

const char port_version[] = "Dreamcast fixture";
static const char *legacy;
static int fixed, headless, called;
unsigned dc_tmu_count(unsigned initial, unsigned reload, unsigned control, unsigned blanks);
void port_log(const char *fmt, ...) { (void)fmt; }
const char *host_arg(const char *name) { assert(!strcmp(name, "--tick-hz")); return legacy; }
int host_fixed_clock(void) { return fixed; }
int host_headless(void) { return headless; }
static int poll(void) { ++called; return 23; }
static int fallback(void) { return 7; }

/* Unexpected host calls abort the fixture. */
#include <stdlib.h>
void dc_fixture_unexpected(void) { abort(); }
int g_play_stats = -1, g_prof_on, g_scrub_replaying;
u32 port_vblank_count(void) { return 60; }
u64 host_ticks(u32 hz) { static u64 now; now += hz / 144; return now; }
int gfx_capture_asked(void) { return 0; }
int gfx_can_show(void) { return 1; }
#pragma comment(linker, "/alternatename:_dc_net_paced=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_disc_close=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_disc_open=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_disc_read_error=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_disc_read_file=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_disc_read_ip=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_g_gfx=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_gfx_capture_bmp=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_gfx_capture_rgb=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_gfx_presented_fps=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_gfx_vmu_mode=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_gfx_vmu_set_mode=_dc_fixture_unexpected")
u32 guest_fold(u32 addr) { return (addr & 0x1fffffffu) | 0x80000000u; }
#pragma comment(linker, "/alternatename:_guest_is_ram=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_host_tick_phase=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_lockstep_pad=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_lockstep_time=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_lockstep_timer=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_lockstep_watch=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_pace_nap_until=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_pad_style_poll=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_play_stats_draw_slow=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_play_stats_idle_slow=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_port_desc_dc_ip=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_port_exit=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_port_media_fail=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_port_media_mismatch=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_port_region_select=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_port_setting_get_int=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_port_sha256_hex=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_port_speed_rate=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_prof_enter=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_prof_leave=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_pvr_pack_available=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_pvr_pack_choice=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_pvr_pack_choices=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_pvr_pack_set_choice=_dc_fixture_unexpected")
#pragma comment(linker, "/alternatename:_scene_carry=_dc_fixture_unexpected")

static void rates(void)
{
    DcNativeC n = {1, NULL, NULL, 30, {30, 50, 60, 120, 144}, {0}, NULL};
    for (unsigned i = 0; i < 5; i++) {
        unsigned hz = n.choices[i], ticks = 0, blanks = 0;
        port_rates.sim_hz = hz;
        assert(dc_rate_start(&n) && dc_rate_hz() == hz && port_sim_hz() == 60);
        dc_rate_count(2);
        assert(!dc_rate_flip(0) && !dc_rate_between());
        for (unsigned k = 1; k <= 14400; k++) {
            unsigned passes = k * hz / 30 - (k - 1) * hz / 30;
            for (unsigned j = 0; j < passes; j++) {
                dc_rate_count(2);
                assert(dc_rate_steps() == passes && dc_rate_steps() == passes);
                assert(dc_rate_between() == (j != 0));
                blanks += dc_rate_flip(2);
                ticks++;
            }
            assert(blanks == k * 2 && ticks == k * hz / 30 && !dc_rate_between());
        }
        printf("%u Hz: %u passes in %u blanks\n", hz, ticks, blanks);
    }
    for (unsigned own = 30; own <= 60; own += 30) {
        n.hz = own;
        assert(dc_rate_start(&n));
        for (unsigned count = 1; count <= 4; count++) {
            dc_rate_count(count);
            assert(dc_rate_steps() == 1 && dc_rate_blanks(count) == count && dc_rate_flip(count) == count);
        }
    }
    legacy = "120";
    assert(dc_rate_start(&n) && dc_rate_hz() == 120);
    port_rates.sim_hz = 144;
    assert(dc_rate_start(&n) && dc_rate_hz() == 144);
    legacy = "144x";
    assert(!dc_rate_start(&n));
    legacy = NULL;
    n.choices[4] = 0;
    port_rates.sim_hz = 144;
    assert(!dc_rate_start(&n));
}

void dc_test_pacer(void);

int main(int argc, char **argv)
{
    static const u8 nop[] = {11, 0, 9, 0}, wrong[] = {11, 0, 8, 0};
    if (argc == 2 && !strcmp(argv[1], "--version")) {
        printf("%s\n", port_console.version);
        return 0;
    }
    assert(!strcmp(port_console.version, port_version));
#ifdef PORT_DC_NATIVE_C
    assert(port_console.native_c_digest == port_native_c.digest && port_native_c.n);
    DcHookSite site = {port_native_c.pcs[0] & 0x1fffffffu, 0};
    assert(dc_native_c_contains(site.addr) && !dc_hook_sites(&site, 1));
    assert(!dc_hook_count());
#else
    assert(!port_console.native_c_digest);
#endif
    assert(dc_is_rts_nop(nop, 4, 0) && !dc_is_rts_nop(wrong, 4, 0));
    assert(!dc_is_rts_nop(nop, 3, 0) && !dc_is_rts_nop(nop, 4, ~0u));
    assert(dc_tmu_count(~0u, ~0u, 2, 60) == ~0u - 781250u);
    assert(dc_tmu_count(~0u, ~0u, 0, 60) == ~0u - 12500000u);
    assert(dc_tmu_count(0, 99, 2, 60) == 50);
    dc_host_register();
    assert(dc_host_poll(fallback) == 7 && !called);
    DcHost host = {0};
    host.poll = poll;
    dc_host_install(&host);
    host.poll = NULL;
    assert(dc_host_poll(fallback) == 23 && called == 1 && !dc_host.setup);
    dc_host_install(NULL);
    assert(dc_host_poll(fallback) == 7);
    rates();
#ifdef DC_TEST_PACER
    dc_test_pacer();
#endif
    puts("Dreamcast checks passed");
    return 0;
}
