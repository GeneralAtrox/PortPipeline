/* The game's compiled native functions (native_c/manifest.json, tools/dc_native_c.py): what they need of the runtime
 * beside the generated dispatch rows, a call before the game starts and one after its memory went back. */
#include "platform.h"
#include "port.h"
#include "dc_hook.h"
#include "dc_observe.h"
#include "dc_native_c.h"
#include "dc_rate.h"

extern const DcNativeC port_native_c_none;
const DcNativeC port_native_c_none = {0};
#pragma comment(linker, "/alternatename:_port_native_c=_port_native_c_none")

int dc_native_c_contains(unsigned addr)
{
    for (unsigned i = 0; i < port_native_c.n; ++i)
        if (guest_fold(addr) == guest_fold(port_native_c.pcs[i])) return 1;
    return 0;
}

void dc_native_c_start(void)
{
    if (!port_native_c.n) return;
    port_log("native_c: %u compiled native functions, hook_count %u, observer_count %u\n",
             port_native_c.n, dc_hook_count(), dc_observers);
    if (port_native_c.init) port_native_c.init();
}

void dc_native_c_reset(void)
{
    if (port_native_c.reset) port_native_c.reset();
}
