/* B2 kmStopDisplayFrameBuffer, Speed Devils and Giga Wing.
 * The resets may change both shadows. Reload them before blanking again. */
#include "dc_pacer/guest.h"

static void blank_display(void)
{
    call2(FN_KMI_WRITE_REGISTER, 0x44u, rd32(KM_FB_R_CTRL) & ~1u);
    call2(FN_KMI_WRITE_REGISTER, 0xe8u, rd32(KM_VO_CONTROL) | 8u);
}

u32 dc_display_stop(void)
{
    blank_display();
    call0(FN_KMI_RESET_INTERRUPT_COUNTERS);
    call0(FN_KMI_RESET_TILE_ACCELERATOR);
    blank_display();
    u32 count = rd32(KM_VBLANK_COUNT);
    while (rd32(KM_VBLANK_COUNT) == count) tc_spin();
    wr32(KM_DISPLAY_STOPPED, 1);
    return 0;
}
