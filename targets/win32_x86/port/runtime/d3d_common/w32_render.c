#include "w32_packs.h"
#include "ffp.h"

static void close_renderer(void)
{
    if (g_gfx.dev) {
        scrub_pick_close();
        ff_close();
        if (g_gfx.headless) gfx_shutdown();
    }
}

const WPack w_pack_d3d_common={.close=close_renderer};
