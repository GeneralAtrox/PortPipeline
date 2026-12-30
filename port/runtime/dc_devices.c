/* Device activation order matters when an interrupt makes a nested call.
 * Advance the live list so devices started by an earlier step run this pass. */
#include "dc_devices.h"
#include "dc_observe.h"

/* sy_chain is an optional SDK module. Only that module starts DC_MAPLE_CHAIN. */
void dc_no_chain(void) {}
#pragma comment(linker, "/alternatename:_sy_chain_maple_sample=_dc_no_chain")

#include "dc_rewind_region.h"
static struct {
    DcDevice device;
    unsigned prior_observers;
} active[DC_DEVICE_COUNT];
unsigned dc_devices_active;

void dc_device_start(DcDevice device)
{
    if ((unsigned)device >= DC_DEVICE_COUNT) return;
    for (unsigned i = 0; i < dc_devices_active; i++)
        if (active[i].device == device) return;
    active[dc_devices_active].device = device;
    active[dc_devices_active++].prior_observers = dc_observers;
}

/* With legacy instrumentation, stop at its next registration. Otherwise
 * run to the end without mapping a guest PC or creating an observer frame. */
unsigned dc_devices_step(unsigned index, int returning, unsigned before_observer)
{
    while (index < dc_devices_active && active[index].prior_observers < before_observer) {
        DcDevice device = active[index++].device;
        if (returning) {
            if (device == DC_MAPLE_CHAIN) sy_chain_maple_sample();
        } else if (device == DC_TA) kamui_ta_step();
        else if (device == DC_MAPLE) maple_bus_step();
    }
    return index;
}
