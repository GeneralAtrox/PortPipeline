/* What Kamui does at a vertical blank (kmiVblankInHandler): counts the blanks down that a frame stays, and when they
 * have run out flips, sends the next frame's display lists and starts the renderer.
 *
 * A frame goes round a ring of four: ready, transferring, transferred, rendering, rendered, displayed. */
#include "dc_pacer/guest.h"

#define CONFIGURATION_FIELD_FROM_SPG 0x2u
#define DISPLAY_INTERLACE 0x4u
#define EVENT_VBLANK_IN 0x2u
#define SPG_STATUS_FIELD 0x400u
#define SPG_STATUS_FIELD_SHIFT 10
#define FB_R_CTRL_ENABLE 0x1u
#define SOFTRESET_CORE 0x2u
#define SOFTRESET_BUS 0x4u
#define RESET_WAIT_VBLANKS 16u
#define FRAMES 4u

enum { FRAME_ABORTED = -1, FRAME_TRANSFERRING = 2, FRAME_RENDERING = 4, FRAME_RENDERED = 5 };

static u32 display_field(void)
{
    u32 field;

    if (rd32(KM_CONFIGURATION) & CONFIGURATION_FIELD_FROM_SPG)
        return (rd32(PVR_SPG_STATUS) & SPG_STATUS_FIELD) >> SPG_STATUS_FIELD_SHIFT;
    field = (rd32(AT_KM_FIELD_TOGGLE) + 1u) & 1u;
    wr32(AT_KM_FIELD_TOGGLE, field);
    return field;
}

/* The gate that sets the frame rate: 1 when this vertical blank is not one to flip at. A flip that is overdue does not
 * wait for the count. */
static int skip_this_vblank(void)
{
    if ((rd32(KM_DISPLAY_MODE) & DISPLAY_INTERLACE) && rd32(AT_KM_CURRENT_FIELD) == 1u) return 1;
    wr32(KM_VSYNC_COUNTDOWN, rd32(KM_VSYNC_COUNTDOWN) - 1u);
    if ((s32)rd32(KM_VSYNC_COUNTDOWN) < 0) {
        wr32(KM_VSYNC_COUNTDOWN, rd32(KM_VSYNC_RELOAD));
        return 0;
    }
    if (!rd32(AT_KM_FLIP_OVERDUE)) return 1;
    wr32(AT_KM_FLIP_OVERDUE, 0);
    return 0;
}

static void soft_reset(u32 parts)
{
    wr32(PVR_SOFTRESET, parts);
    wr32(PVR_SOFTRESET, 0);
}

static void lay_out_regions(u32 buffer)
{
    TcArgs a = {{0}, {0}, {0}, {0}};

    a.s[1] = ~rd32(KM_AUTOSORT_DISABLED) & 1u;
    a.s[0] = buffer;
    a.r[1] = rd32(KM_REGION_PASS_FLAGS);
    a.r[3] = 1u;
    a.r[0] = rd32(KM_REGION_LAYOUT);
    dc_native_callv(FN_KMI_CREATE_REGION_ARRAY, &a);
}

/* A reset is under way: after 16 vertical blanks the frame buffer's write registers come back. */
static void wait_for_reset(void)
{
    increment(KM_RESET_WAIT);
    if (rd32(KM_RESET_WAIT) <= RESET_WAIT_VBLANKS) return;
    wr32(PVR_FB_W_CTRL, rd32(KM_FB_W_CTRL));
    wr32(PVR_FB_W_LINESTRIDE, rd32(KM_FB_W_LINESTRIDE));
    wr32(PVR_FB_X_CLIP, rd32(KM_FB_X_CLIP));
    wr32(PVR_FB_Y_CLIP, rd32(KM_FB_Y_CLIP));
    wr32(KM_RENDER_BUSY, 0);
    wr32(KM_RESET_WAIT, 0);
}

/* Without a render timeout the renderer counts as done by the next flip. */
static void end_render(u32 frame)
{
    wr32(KM_FRAME_STATE(frame), FRAME_RENDERED);
    if (rd32(KM_RENDER_BUSY)) increment(KM_RENDER_TIMEOUTS);
    wr32(KM_RENDER_BUSY, 0);
    soft_reset(SOFTRESET_CORE);
}

static void abort_hung_render(u32 frame)
{
    increment(KM_RENDER_WAIT);
    if (rd32(KM_RENDER_WAIT) <= rd32(KM_RENDER_TIMEOUT)) return;
    increment(KM_RENDER_TIMEOUTS);
    wr32(PVR_FB_R_CTRL, rd32(KM_FB_R_CTRL) & ~FB_R_CTRL_ENABLE);
    soft_reset(SOFTRESET_CORE | SOFTRESET_BUS);
    wr32(PVR_FB_R_CTRL, rd32(KM_FB_R_CTRL));
    lay_out_regions(0);
    lay_out_regions(1u);
    wr32(KM_FRAME_STATE(frame), FRAME_RENDERED);
    wr32(KM_RENDER_BUSY, 0);
    increment(AT_KM_RENDER_RETRIES);
    wr32(KM_RENDER_WAIT, 0);
}

static void abort_hung_transfer(u32 frame)
{
    increment(KM_TRANSFER_WAIT);
    if (rd32(KM_TRANSFER_WAIT) <= rd32(KM_TRANSFER_TIMEOUT)) return;
    increment(KM_TRANSFER_TIMEOUTS);
    call0(FN_KMI_DMA_HAZARD_RESET);
    wr32(KM_FRAME_STATE(frame), (u32)FRAME_ABORTED);
    wr32(KM_TRANSFER_BUSY, 0);
    wr32(KM_TRANSFER_WAIT, 0);
}

/* 1 while the tile accelerator or the renderer still works; gives up on one that hangs. */
static int driver_is_busy(void)
{
    u32 busy = 0;

    if (rd32(KM_DIRECT_TRANSFER_ACTIVE)) return 1;
    if (rd32(KM_RESET_PENDING)) {
        wait_for_reset();
        return 1;
    }
    for (u32 frame = 0; frame < FRAMES; frame++) {
        s32 state = (s32)rd32(KM_FRAME_STATE(frame));
        if (state < 0 || state & 1) continue; /* a unit works on a frame while its state is an even one */
        if (!rd32(KM_RENDER_TIMEOUT) && state == FRAME_RENDERING) {
            end_render(frame);
            continue;
        }
        wr32(AT_KM_FLIP_OVERDUE, 1u);
        busy = 1u;
        if (state == FRAME_RENDERING) abort_hung_render(frame);
        else if (state == FRAME_TRANSFERRING) abort_hung_transfer(frame);
    }
    return (busy | rd32(KM_RENDER_BUSY)) != 0;
}

/* 1 when the display lists could not be sent. */
u32 dc_kamui_vblank(void)
{
    wr32(SB_ISTNRM, ISTNRM_VBLANK_IN);
    wr32(KM_INTERRUPT_EVENTS, rd32(KM_INTERRUPT_EVENTS) | EVENT_VBLANK_IN);
    increment(KM_VBLANKS_WAITED);
    wr32(AT_KM_CURRENT_FIELD, display_field());
    if (skip_this_vblank() || driver_is_busy()) return 0;
    call0(FN_KMI_FLIP_RENDERED_FRAME);
    if (!call0(FN_KMI_START_TRANSFER)) return 1u;
    call0(FN_KMI_START_RENDER);
    wr32(KM_FRAME_PENDING, 0);
    return 0;
}
