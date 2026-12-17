#ifndef MA_PANEL_H
#define MA_PANEL_H
#include "present.h"

enum { MA_WIDTH = 536, MA_HEIGHT = 396 };
#define MA_GOLD RGB(220,178,74)
#define MA_TEXT RGB(225,225,217)
#define MA_MUTED RGB(158,165,168)
static struct {
    HDC dc;
    HBITMAP bitmap;
    HFONT title, body;
    void *pixels;
    ID3D11Texture2D *texture;
    ID3D11ShaderResourceView *view;
} ma_panel;

static void ma_panel_stop(void)
{
    if (ma_panel.view) ID3D11ShaderResourceView_Release(ma_panel.view);
    if (ma_panel.texture) ID3D11Texture2D_Release(ma_panel.texture);
    if (ma_panel.dc) DeleteDC(ma_panel.dc);
    if (ma_panel.bitmap) DeleteObject(ma_panel.bitmap);
    if (ma_panel.body) DeleteObject(ma_panel.body);
    if (ma_panel.title) DeleteObject(ma_panel.title);
    memset(&ma_panel, 0, sizeof ma_panel);
}

static int ma_panel_start(void)
{
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = MA_WIDTH;
    info.bmiHeader.biHeight = -MA_HEIGHT;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    ma_panel.dc = CreateCompatibleDC(NULL);
    ma_panel.bitmap = CreateDIBSection(ma_panel.dc, &info, DIB_RGB_COLORS, &ma_panel.pixels, NULL, 0);
    ma_panel.title = CreateFontA(-24,0,0,0,600,0,0,0,0,0,0,ANTIALIASED_QUALITY,0,"Bahnschrift");
    ma_panel.body = CreateFontA(-18,0,0,0,500,0,0,0,0,0,0,ANTIALIASED_QUALITY,0,"Bahnschrift");
    D3D11_TEXTURE2D_DESC desc = {0};
    desc.Width = MA_WIDTH;
    desc.Height = MA_HEIGHT;
    desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (!ma_panel.dc || !ma_panel.bitmap || !ma_panel.body || !ma_panel.title ||
        FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &desc, NULL, &ma_panel.texture)) ||
        FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)ma_panel.texture,
                                                     NULL, &ma_panel.view))) {
        ma_panel_stop();
        return 0;
    }
    SelectObject(ma_panel.dc, ma_panel.bitmap);
    SetBkMode(ma_panel.dc, TRANSPARENT);
    return 1;
}

static void ma_rect(int x, int y, int width, int height, COLORREF colour)
{
    RECT r = {x,y,x+width,y+height};
    SetDCBrushColor(ma_panel.dc, colour);
    FillRect(ma_panel.dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
}

static void ma_text(int x, int y, COLORREF colour, const char *s)
{
    SetTextColor(ma_panel.dc, colour);
    TextOutA(ma_panel.dc, x, y, s, (int)strlen(s));
}

static void ma_row(int y, int id, const char *label, const char *value)
{
    int chosen = ma_ui.cursor == id;
    if (chosen) {
        ma_rect(12, y-6, MA_WIDTH-24, 30, RGB(74,40,28));
        ma_rect(12, y-6, 4, 30, MA_GOLD);
    }
    ma_text(28, y, chosen ? MA_GOLD : MA_TEXT, label);
    if (value) ma_text(274, y, MA_TEXT, value);
}

static void ma_draw_setup(void)
{
    const MaSetup *s = &ma_ui.setup;
    char line[80];
    ma_row(76, 0, "Game Type", ma_modes[s->mode]);
    sprintf_s(line, sizeof line, "%u", s->players);
    ma_row(120, 1, "Max Players", line);
    if (s->mode == MA_STORY) {
        ma_text(28, 224, MA_GOLD, "Co-Op Campaign");
        ma_text(28, 254, MA_TEXT, "Each player keeps a copy for solo play.");
    } else {
        sprintf_s(line, sizeof line, "%u", s->bots);
        ma_row(164, 2, "Number of AI opponents", line);
        ma_row(208, 3, "AI Difficulty", ma_tiers[s->skill]);
        if (ma_team()) {
            sprintf_s(line, sizeof line, "Team 1   %u AI             Team 2   %u AI", s->bots/2, s->bots/2);
            ma_text(28, 265, MA_GOLD, line);
        }
    }
    ma_text(28, 309, MA_MUTED, "Left / Right   Change");
}

static void ma_draw_room(void)
{
    char text[96];
    const MaSetup *s = &ma_ui.setup;
    ma_text(28, 64, MA_TEXT, ma_modes[s->mode]);
    ma_text(28, 106, MA_GOLD, "Player");
    ma_text(214, 106, MA_GOLD, "'Mech");
    ma_text(388, 106, MA_GOLD, "Skin");
    for (int i = 0; i < 4; ++i) {
        if (!(ma_ui.seats & (1u << i))) continue;
        int y = 143 + 34*i;
        sprintf_s(text, sizeof text, "Player %d%s", i+1, i ? "" : "   /   Host");
        ma_text(28, y, MA_TEXT, text);
        ma_text(214, y, MA_TEXT, ma_mechs[s->mech[i]]);
        ma_text(388, y, MA_TEXT, ma_skins[s->skin[i]]);
    }
    ma_text(28, 309, MA_MUTED, "Left / Right   'Mech          Up / Down   Skin");
}

static void ma_overlay(void)
{
    static const char *const headings[] = {"MULTIPLAYER", "ONLINE", "SETUP NEW GAME", "STAGING", "JOIN GAME"};
    if (!ma_ui.active || (!ma_panel.view && !ma_panel_start())) return;
    ma_rect(0,0, MA_WIDTH,MA_HEIGHT, RGB(9,13,16));
    ma_rect(0,48, MA_WIDTH,2, MA_GOLD);
    ma_rect(0,352, MA_WIDTH,1, MA_GOLD);
    SelectObject(ma_panel.dc, ma_panel.title);
    ma_text(23, 12, MA_TEXT, headings[ma_ui.page]);
    SelectObject(ma_panel.dc, ma_panel.body);
    if (ma_ui.page == MA_LOCAL) {
        ma_row(130, 0, "Local Xbox", NULL);
        ma_row(180, 1, "Online", NULL);
    } else if (ma_ui.page == MA_ONLINE) {
        ma_row(76, 0, "Host Lobby", NULL);
        ma_row(111, 1, "Join Game", NULL);
        ma_text(28, 158, MA_GOLD, "OPEN ROOMS");
        if (!ma_ui.count) ma_text(28, 198, MA_MUTED, "No open rooms");
        int first = ma_ui.cursor > 5 ? ma_ui.cursor - 5 : 0;
        for (int i = first; i < ma_ui.count && i < first+4; ++i) {
            char capacity[32];
            NpMatchRoom *r = &ma_ui.rooms[i];
            if (r->max) sprintf_s(capacity, sizeof capacity, "%d / %d", r->used, r->max);
            else strcpy_s(capacity, sizeof capacity, "LAN");
            ma_row(195 + 33*(i-first), i+2, r->name, capacity);
        }
    } else if (ma_ui.page == MA_SETUP) ma_draw_setup();
    else if (ma_ui.page == MA_STAGING) ma_draw_room();
    else ma_text(28, 136, MA_TEXT, "Waiting for the host to launch...");
    ma_text(28, 330, MA_GOLD, ma_ui.notice);
    ma_text(28, 365, RGB(243,122,105), "(B)  Cancel");
    if (ma_ui.page != MA_JOINING)
        ma_text(395, 365, RGB(131,216,104), ma_ui.page == MA_STAGING ? "(A)  Launch" : "(A)  Select");
    GdiFlush();
    ID3D11DeviceContext_UpdateSubresource(g_gfx.ctx, (ID3D11Resource *)ma_panel.texture,
                                          0, NULL, ma_panel.pixels, MA_WIDTH*4, 0);
    xbp_local_sprite(ma_panel.view, NULL, 52, 42, MA_WIDTH, MA_HEIGHT);
}
#endif
