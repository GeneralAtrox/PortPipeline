/* Ninja's start-up (njInitSystem): the display mode, the driver's configuration and callbacks, and the number of
 * vertical blanks a frame stays, which goes to kmSetWaitVsyncCount. */
#include "dc_pacer/guest.h"

/* mode bits */
#define MODE_CABLE 0x3u
#define MODE_CABLE_VGA 0x1u
#define MODE_WIDTH_640 0x10u
#define MODE_HEIGHT_480 0x20u
#define MODE_HEIGHT_EXTENDED 0x40u
#define MODE_KAMUI 0xfffu
#define MODE_ANTIALIAS 0x10000u
#define MODE_PAL_LINES 0xe0000u
#define MODE_PAL_LINES_SHIFT 17

/* the video encoder's cable */
#define VIDEO_VGA 0x000u
#define VIDEO_RESERVED 0x100u
#define VIDEO_RGB 0x200u
#define VIDEO_VBS 0x300u

#define VO_CONTROL_BLANK 0x8u
#define SBREV_FIRST_FINAL 10u
#define EARLY_CONSOLE_BORDER 0xffff6600u

#define SCREEN_W (AT_NJ_SCREEN + 4u)
#define SCREEN_H (AT_NJ_SCREEN + 8u)
#define CONFIGURATION_BYTES 0x60u
#define CONFIGURATION(offset) (AT_NJ_SYSTEM_CONFIGURATION + (offset))
#define DISPLAY_LISTS 5u

static void set_width(f32 w, u32 pixels)
{
    wrf32(SCREEN_W, w);
    wr32(AT_NJ_FRAME_SIZE_W, pixels);
}

static void set_height(f32 h, u32 lines)
{
    wrf32(SCREEN_H, h);
    wr32(AT_NJ_FRAME_SIZE_H, lines);
}

static u32 video_of_cable(u32 cable)
{
    switch (cable) {
    case 1: return VIDEO_RESERVED;
    case 2: return VIDEO_RGB;
    default: return VIDEO_VBS;
    }
}

/* kmSetDisplayMode's bits a pixel. A frame buffer mode Ninja does not know leaves the register's last value. */
static u32 kamui_pixel_format(s32 frame)
{
    switch (frame) {
    case 0: case 1: case 3: case 4: case 5: return (u32)frame;
    default: return AT_NJ_SCREEN;
    }
}

/* PAL's taller pictures: 248 to 280 lines, or twice as many. */
static void set_pal_extension(u32 mode)
{
    u32 step = (mode & MODE_PAL_LINES) >> MODE_PAL_LINES_SHIFT, lines;

    wr32(AT_NJ_PAL_EXTENSION, step);
    call2(FN_KM_SET_PALEXT_CALLBACK, FN_NJ_PAL_EXT_CALLBACK_FUNC, 0);
    lines = 248u + 8u * step;
    if (rd32(AT_NJ_FRAME_SIZE_H) != 240u) lines *= 2u;
    if (step <= 4u) wr32(AT_NJ_FRAME_SIZE_H, lines);
}

static void fill_configuration(void)
{
    wr32(CONFIGURATION(0x00u), CONFIGURATION_BYTES);
    wr32(CONFIGURATION(0x04u), 1u); /* clears the frame buffers */
    wr32(AT_NJ_FRAME_SURFACES, AT_NJ_FRAME_SURFACE_0);
    wr32(AT_NJ_FRAME_SURFACES + 4u, AT_NJ_FRAME_SURFACE_1);
    wr32(CONFIGURATION(0x08u), AT_NJ_FRAME_SURFACES);
    wr32(CONFIGURATION(0x10u), 0); /* strip buffer height */
    wr32(CONFIGURATION(0x14u), 0); /* texture structures */
    wr32(CONFIGURATION(0x1cu), rd32(AT_NJ_TEXTURE_MEMORY_SIZE));
    wr32(AT_NJ_VERTEX_BUFFER_WORDS, 0);
    wr32(CONFIGURATION(0x20u), AT_NJ_VERTEX_BUFFER_DESC);
    wr32(CONFIGURATION(0x24u), 0); /* the vertex buffer and its size: njInitVertexBuffer */
    wr32(CONFIGURATION(0x28u), 0);
    for (u32 list = 0; list < DISPLAY_LISTS; list++) wrf32(CONFIGURATION(0x2cu) + list * 4u, 0.0f);
}

u32 dc_ninja_system(u32 mode, s32 frame, u32 count)
{
    u32 cable_type = mode & MODE_CABLE, antialias = 0, r0;

    wr32(AT_NJ_DISPLAY_MODE, mode);
    wr32(AT_NJ_FRAME_MODE, (u32)frame);
    wr32(AT_NJ_WAITVSYNC_COUNT, count);
    if (mode & MODE_WIDTH_640) set_width(640.0f, 640u);
    else set_width(320.0f, 320u);
    if (mode & MODE_HEIGHT_480) set_height(480.0f, 480u);
    else set_height(240.0f, 240u);
    if (cable_type == MODE_CABLE_VGA) {
        call0(FN_WAIT_VSYNC);
        call1(FN_NJ_SET_VIDEO_MODE, VIDEO_VGA);
        set_width(640.0f, 640u);
        set_height(480.0f, 480u);
    } else {
        u32 cable = call0(FN_SY_CBL_CHECK_CABLE);
        call0(FN_WAIT_VSYNC);
        call1(FN_NJ_SET_VIDEO_MODE, video_of_cable(cable));
    }
    if (mode & MODE_ANTIALIAS) {
        antialias = 1u;
        wrf32(SCREEN_W, rdf32(SCREEN_W) * 2.0f);
        if (rdf32(SCREEN_H) == 240.0f) wrf32(SCREEN_H, 480.0f);
    }

    wr32(PVR_VO_CONTROL, rd32(PVR_VO_CONTROL) | VO_CONTROL_BLANK);
    wr32(SB_ISTNRM, ISTNRM_VBLANK_IN);
    while (!(rd32(SB_ISTNRM) & ISTNRM_VBLANK_IN)) {
    }
    call1(FN_KM_INIT_DEVICE, cable_type);
    if (mode & MODE_HEIGHT_EXTENDED) set_pal_extension(mode);
    call4(FN_KM_SET_DISPLAY_MODE, mode & MODE_KAMUI, kamui_pixel_format(frame), 1u, antialias);

    fill_configuration();
    wr32(AT_NJ_EOR_CHECK_ENABLED, 0);
    wr32(AT_NJ_RENDER_BUSY, 0);
    wr32(AT_NJ_VERTEX_TRANSFER_PENDING, 1u);
    wr32(AT_NJ_FATAL_ERROR, 0);
    call2(FN_KM_SET_EOR_CALLBACK, FN_NJ_SET_EOR_FLAG, 0);
    call2(FN_KM_SET_END_OF_VERTEX_CALLBACK, FN_NJ_SET_EOV_FLAG, 0);
    call1(FN_KM_SET_FATAL_ERROR_CALLBACK, FN_NJ_SET_ERR_FLAG);
    call1(FN_KM_SET_WAIT_VSYNC_COUNT, rd32(AT_NJ_WAITVSYNC_COUNT));
    r0 = call0(FN_NJ_INIT_GLOBAL);
    if ((tc_hw_read32(SB_SBREV) & 0xffu) < SBREV_FIRST_FINAL) {
        call1(FN_NJ_SET_BORDER_COLOR, EARLY_CONSOLE_BORDER);
        r0 = call0(rd32(AT_NJ_BOOT_ROM_RESET));
    }
    return r0;
}
