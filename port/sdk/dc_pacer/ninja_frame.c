/* The end of a frame (njWaitVSync): waits until the renderer is done with the frame before, for ten vertical blanks at
 * most, then renders this one and flips. The flip holds the frame for its vertical blanks, at the rate the kit runs. */
#include "dc_pacer/guest.h"

#define RENDER_TIMEOUT_MICROSECONDS 166000u

u32 dc_ninja_frame(void)
{
    static const u32 start_vertex[] = {AT_NJ_START_VERTEX_OP, AT_NJ_START_VERTEX_OM, AT_NJ_START_VERTEX_TP,
                                       AT_NJ_START_VERTEX_TM, AT_NJ_START_VERTEX_PT};
    u32 waited = 0, starts;

    wr32(AT_NJ_FLIP_START_TIME, call0(FN_SY_TMR_GET_COUNT));
    if (rd32(AT_NJ_EOR_CHECK_ENABLED)) {
        while (rd32(AT_NJ_RENDER_BUSY) && waited < RENDER_TIMEOUT_MICROSECONDS) {
            u32 now = call0(FN_SY_TMR_GET_COUNT);
            waited = call1(FN_SY_TMR_COUNT_TO_MICRO, call2(FN_SY_TMR_DIFF_COUNT, rd32(AT_NJ_FLIP_START_TIME), now));
        }
        if (waited < RENDER_TIMEOUT_MICROSECONDS) call0(FN_NJ_EXE_EOR_FUNCTION);
    }
    wr32(AT_NJ_RENDER_BUSY, 1u);
    call0(FN_KM_RENDER);
    wr32(AT_NJ_CALC_VERTEX, 0);
    wr32(AT_NJ_CALC_POLYGON, 0);
    wr32(AT_NJ_DRAW_POLYGON, 0);
    increment(AT_NJ_VSYNC_COUNT);
    call0(FN_KM_FLIP_FRAME_BUFFER);
    call0(FN_PD_EXEC_PERIPHERAL_SERVER);
    wr32(AT_NJ_FLIP_END_TIME, call0(FN_SY_TMR_GET_COUNT));
    starts = rd32(AT_NJ_VERTEX_BUFFER_DESC);
    for (u32 list = 0; list < 5u; list++) wr32(start_vertex[list], rd32(starts + list * 4u));
    return AT_NJ_START_VERTEX_TP; /* what the original leaves in r0 */
}
