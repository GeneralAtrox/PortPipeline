/* Saturn console identity, shared by the host and the dispatch link fixture.
 * Include after sat_game.h in exactly one translation unit. */
#include "console.h"
#include "sat_native.h"
#ifdef SAT_NATIVE_COUNT
static const u8 native_digest[32] = SAT_NATIVE_BYTES;
#define SAT_DIGEST native_digest
#else
#define SAT_DIGEST NULL
#endif
#define SAT_CONSOLE_FLAGS (PORT_CONSOLE_FPSCAP | PORT_CONSOLE_ONLINE | PORT_CONSOLE_SPEED | PORT_CONSOLE_FCAP | PORT_CONSOLE_STEP_LITE) /* online play (sat_net.c): the Online menu */
#ifndef SAT_NATIVE_HZ
#define SAT_NATIVE_HZ SAT_FRAME_HZ
#endif
static const unsigned *sat_sim_rates(void)
{
#ifdef SAT_SIM_RATES
    static const unsigned rates[] = {SAT_SIM_RATES};
#elif SAT_NATIVE_HZ == 50
    static const unsigned rates[] = {50, 60, 100, 120, 144, 0};
#else
    static const unsigned rates[] = {SAT_NATIVE_HZ, 120, 144, 0};
#endif
    return rates;
}
const PortConsole port_console = {"saturn", "Saturn", SAT_GAME_NAME, SAT_VERSION, 320u, 224u, SAT_NATIVE_HZ, SAT_CONSOLE_FLAGS, 0, NULL, SAT_DIGEST, sat_sim_rates};
