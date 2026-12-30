// Compile with /std:c++20 /EHsc /Gy, link clock.obj and path_utf8.obj.
#include <cassert>
#include <cstdio>
#include "rate_options.h"
#include "audio_rate.h"

extern "C" {
#include "netplay.h"
#include "session.h"
#include "perf.h"
#include "play_hitch.h"
const PortConsole port_console = {"test", "test", "test", "1", 320, 240, 60};
NpSession *np_current(void) { return nullptr; }
int np_silent(void) { return 0; }
void session_time(HostTime *) {}
int session_save_replayed(const char *, void *, u32) { return -2; }
void session_save_read(const char *, const void *, u32, int) {}
int g_perf_on, g_perf_frames;
u64 perf_timer_clock(void) { return 0; }
void perf_timer_add(int, u64) {}
u64 hitch_begin(void) { return 0; }
void hitch_end(int, u64) {}
s64 port_speed_counter(void) { return 0; }
}

int main()
{
    for (auto mode : {"tick", "auto", "off"}) {
        std::vector<std::string> args{"port", "--present", mode};
        assert(!host::rate_options(args, port_rates));
    }
    std::vector<std::string> invalid{"port", "--present", "invalid"};
    assert(host::rate_options(invalid, port_rates));
    assert(port_sim_hz() == 60);
    host_set_fixed_clock(1);
    for (unsigned hz : {30u, 50u, 60u, 120u, 144u}) {
        auto s = std::to_string(hz);
        std::vector<std::string> args{"port", "--tick-hz", "30", "--tick-rate", "double", "--fps", "0",
                                      "--present-hz", s, "--sim-hz", s};
        assert(!host::rate_options(args, port_rates));
        assert(port_sim_hz() == hz && port_rates.present_hz == hz);
        assert(args[1] == "--tick-hz" && args[3] == "--tick-rate" && args[7] == "--fps");
        host_virt_restore(0);
        for (u64 k = 1; k <= 14400; ++k) {
            u64 t = k * VIRT_HZ / hz;
            if (hz != 144) assert(t == k * (VIRT_HZ / hz));
            host_virt_to_tick();
            assert(*host_virt_ptr() == t && host_tick_phase(0) == 0);
            host_virt_restore(t - 1);
            assert(host_tick_phase(0) == 65535);
            host_virt_to_tick();
            assert(*host_virt_ptr() == t);
            host_virt_restore(t);
            assert(host_tick_phase(0) == 0);
        }
        for (unsigned rate : {44100u, 48000u}) {
            unsigned carry = 0;
            u64 samples = 0;
            for (u64 k = 1; k <= 14400; ++k) {
                samples += port_tick_samples(rate, hz, &carry);
                assert(samples == k * rate / hz && carry == k * rate % hz);
            }
        }
    }
    for (auto opt : {"--sim-hz", "--present-hz"}) {
        std::vector<std::string> args{"port", opt};
        assert(host::rate_options(args, port_rates));
        for (auto bad : {"", "-1", "0", "146", "60.0", "60x", "+60", " 60", "4294967356"}) {
            args = {"port", opt, bad};
            assert(host::rate_options(args, port_rates));
        }
    }
    std::vector<std::string> mixed{"port", "--present-hz", "50", "--fps", "120", "--sim-hz", "30", "--sim-hz", "60"};
    assert(!host::rate_options(mixed, port_rates));
    assert(port_rates.present_hz == 120 && port_sim_hz() == 60);
    mixed = {"port", "--present-hz", "120", "--fps", "75"};
    assert(!host::rate_options(mixed, port_rates) && port_rates.present_hz == 75);
    puts("PASS rates, presentation modes, clock boundaries, rollback and sample carry");
}
