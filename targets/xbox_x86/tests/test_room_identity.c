/* Exercise the actual room digests, including the executable and disc fields. */
#include <assert.h>
#include <windows.h>
#include <bcrypt.h>
#include "xbp_rewind_internal.h"
#include "xbp_rate.h"
#include "xbp_display.h"
#include "netplay_ui.h"
#include "port_addon.h"
static NpConfig settings;
#include "xbp_net_identity.h"
#ifdef RW_FIBERS
static int doubled;
static const u8 manifest[32] = {7};
const PortConsole port_console = {.tick_hz = 60u, .native_c_digest = manifest};
u32 xbp_room_hz(int high) { return high ? 144u : 60u; }
char xbp_disc_digest[65];
int xbp_rate_for_room(void) { return doubled; }
const PortAddon *port_addon_info(unsigned index)
{
    static const PortAddon a = {.name = "sample", .flags = PORT_ADDON_NETPLAY};
    return index ? NULL : &a;
}
int port_addon_enabled(const char *name) { return !strcmp(name, "sample"); }

int main(void)
{
    u8 legacy[32];
    assert(digest("sample=on\n", 10, legacy));
    assert(identity() && !xbp_net_doubled());
    assert(!memcmp(settings.mod_digest, legacy, sizeof legacy));
    NpConfig native = settings;
    doubled = 1;
    assert(identity() && xbp_net_doubled());
    assert(!memcmp(settings.mod_digest, native.mod_digest, sizeof legacy));
    assert(native.sim_hz == 60u && settings.sim_hz == 144u);
    assert(!memcmp(settings.native_c_digest, manifest, 32));
    assert(!memcmp(settings.code_digest, native.code_digest, sizeof legacy));
    assert(!memcmp(settings.digest, native.digest, sizeof legacy));
    doubled = 0;
    assert(identity() && !memcmp(settings.mod_digest, legacy, sizeof legacy));
    return 0;
}
#endif
