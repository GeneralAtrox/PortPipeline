/* The XFB number is the phase accumulator. Rewind restores it with the guest.
 * Group k starts at ceil(k * hz / native). 30 to 144 repeats 5,5,5,5,4. */
#include <stdio.h>
#include "gc.h"
#include "gc_sim.h"
#include "rate_options.h"

u32 gc_sim_hz(void) { return port_sim_hz(); }
f32 gc_sim_scale(void) { return (f32)port_console.tick_hz / (f32)gc_sim_hz(); }
u32 gc_sim_vi_hz(void) { return gc_sim_hz() == 30u ? 60u : gc_sim_hz(); }

static u32 phase(void) { return (u32)((u64)gc_frame_number() * port_console.tick_hz % gc_sim_hz()); }
u32 gc_sim_subtick(void) { return phase() / port_console.tick_hz; }
u32 gc_sim_steps(void) { return (gc_sim_hz() - phase() + port_console.tick_hz - 1u) / port_console.tick_hz + gc_sim_subtick(); }

int gc_sim_option(const char *arg, const char *value)
{
    if (strcmp(arg, "--sim-hz")) return 0;
    unsigned hz = port_parse_hz(value);
    if (!hz || (port_console.sim_rates ? !port_rate_listed(port_console.sim_rates(), hz) : (hz == 50u || hz == 100u))) {
        fputs("--sim-hz unsupported for this package\n", stderr);
        return -1;
    }
    port_rates.sim_hz = hz;
    return 2;
}
