/* One small cached, opaque strip on the resolved local frame. The guest
 * never sees this texture. Its HUD flag suppresses gameplay hints too. */
static struct {
    u32 *pixels;
    u32 width, height;
    const char *label;
} dr_strip;

static void dr_release_strip(void)
{
    free(dr_strip.pixels);
    dr_strip.pixels = NULL;
    dr_strip.label = NULL;
}

static int dr_raster(const char *label, int height)
{
    HDC dc = CreateCompatibleDC(NULL);
    if (!dc) return 0;
    HFONT font = CreateFontA(-(height * 2 / 3), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, "Segoe UI");
    HGDIOBJ old = SelectObject(dc, font);
    SIZE size = {0};
    int len = (int)strlen(label);
    GetTextExtentPoint32A(dc, label, len, &size);
    int width = size.cx + height;
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void *bits = NULL;
    HBITMAP image = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    dr_release_strip();
    if (image && bits) {
        HGDIOBJ previous = SelectObject(dc, image);
        RECT r = {0, 0, width, height};
        /* DIB's BGR becomes RGBA directly. */
        SetBkColor(dc, RGB(49, 30, 9));
        SetTextColor(dc, RGB(232, 246, 255));
        ExtTextOutA(dc, height / 2, (height - size.cy) / 2, ETO_OPAQUE, &r, label, (UINT)len, NULL);
        GdiFlush();
        size_t bytes = (size_t)width * height * 4;
        dr_strip.pixels = malloc(bytes);
        if (dr_strip.pixels) {
            memcpy(dr_strip.pixels, bits, bytes);
            dr_strip.width = (u32)width;
            dr_strip.height = (u32)height;
            dr_strip.label = label;
            for (int i = 0; i < width * height; i++) dr_strip.pixels[i] |= 0xff000000u;
        }
        SelectObject(dc, previous);
    }
    if (image) DeleteObject(image);
    SelectObject(dc, old);
    if (font) DeleteObject(font);
    DeleteDC(dc);
    return dr_strip.pixels != NULL;
}

#include "host.h"
#include "input_priv.h"

/* The host counts any binding, including Shift on its own, as keyboard
 * activity. Remember the last deliberate choice even after key release. */
static int dr_prompt_style(void)
{
    static int style = -1;
    if (!pad_keyboard_last()) return style = pad_style() == 2 ? 2 : -1;
    if (!input_live() || !g_dev_n) return style = 0;
    if (!style || input_kbm_menu_is_open()) return style;
    /* Use the host's last sample. A released shortcut leaves the host's
     * keyboard flag set, but no game action that would justify a switch. */
    if (SDL_GetModState() & (SDL_KMOD_SHIFT | SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI)) return style;
    HostPad pad;
    if (port_pad_player(0, &pad) &&
        ((pad.buttons & ~(HOST_PAD_SHARE | HOST_PAD_GUIDE)) || pad.x || pad.y || pad.l || pad.r)) style = 0;
    return style;
}

static const char *dr_prompt(void)
{
    static const char *const labels[][3] = {
        {"Z  Select     X  Back     Enter  Start", "A  Select     B  Back     Start  Begin",
         "Cross  Select     Circle  Back     Options  Start"},
        {"Type name     Backspace  Delete     Enter  Accept     Esc  Cancel", "A  Type     B  Delete     Start  Accept",
         "Cross  Type     Circle  Delete     Options  Accept"},
        {"Left / Right  Team     S  Controls     Enter  Start", "D-pad  Team     Y  Controls     Start  Play",
         "D-pad  Team     Triangle  Controls     Options  Play"},
        {"Left click  Shoot / Kick     Right click  Pass / Punch     Enter  Pause",
         "B  Shoot / Kick     A  Pass / Punch     Start  Pause",
         "Circle  Shoot / Kick     Cross  Pass / Punch     Options  Pause"}
    };
    u32 frame = xbp_frame_number();
    if (dr_match_state() == 8 && rd32(0x5658f0)) return NULL;
    if (desktop.notice && frame < desktop.until && !xbp_net_active()) return desktop.notice;
    if (!port_addon_enabled("deathrow_prompts") || !pad_art_on() || frame < 290) return NULL;
    int row = dr_typing() ? 1 : dr_lobby() ? 2 : dr_match_state() == 8 ? 3 : 0;
    if (row == 3 && xbp_net_active()) return NULL;
    /* An Xbox pad (or any pad not PlayStation) already matches the game's own prompts: no strip. Keys show only
     * after the keyboard was used, so nothing covers the intro movies for a player holding a controller. */
    int style = dr_prompt_style();
    if (style < 0) return NULL;
    if (!style && !port_addon_enabled("deathrow_desktop")) {
        if (row == 1) return labels[1][1];
        if (row == 3) return "X  Shoot / Kick     Z  Pass / Punch     Enter  Pause";
    }
    return labels[row][style];
}

static void dr_overlay(void)
{
    if (xbp_local.modal) return;
    const char *label = dr_prompt();
    u32 w = g_gfx.frame_w, h = g_gfx.frame_h;
    if (!label || !g_gfx.frame || w < 320 || h < 240) return;
    u32 height = h / 20;
    if ((dr_strip.label != label || dr_strip.height != height) && !dr_raster(label, (int)height)) return;
    if (dr_strip.width > w) return;
    u32 x = (w - dr_strip.width) / 2, y = h - height;
    D3D11_BOX box = {x, y, 0, x + dr_strip.width, h, 1};
    ID3D11DeviceContext_UpdateSubresource(g_gfx.ctx, (ID3D11Resource *)g_gfx.frame, 0,
                                         &box, dr_strip.pixels, dr_strip.width * 4, 0);
}
