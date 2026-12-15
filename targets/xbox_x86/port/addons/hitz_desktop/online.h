/* The retail mode selector has seven animation scripts. Put Online under
 * the helmet, in its own column, without changing those scripts or RAM. */
enum { ONLINE_X = 78, ONLINE_Y = 320, ONLINE_W = 190, ONLINE_H = 52 };
static struct {
    int focused, visible;
    u32 held, consumed;
    ID3D11ShaderResourceView *image[2];
    ID3D11BlendState *blend;
} hitz_online;

static void hitz_online_reset(void)
{
    hitz_online.focused = hitz_online.visible = 0;
    hitz_online.held = hitz_online.consumed = 0;
}

static void hitz_online_release(void)
{
    for (int i = 0; i < 2; ++i)
        if (hitz_online.image[i]) ID3D11ShaderResourceView_Release(hitz_online.image[i]);
    if (hitz_online.blend) ID3D11BlendState_Release(hitz_online.blend);
    memset(&hitz_online, 0, sizeof hitz_online);
}

/* Consume only the local gesture. Latch the opening press until release
 * so returning from Online cannot also launch the highlighted mode. */
static int hitz_online_input(u32 type, HostPad *pad, const PgNativeMouse *m)
{
    if (port_addon_enabled("nhlhitz_online_ui")) { /* that add-on draws and drives Online itself */
        hitz_online_reset();
        return xbp_local.modal; /* its screen owns the pointer */
    }
    if (type != HITZ_MAIN || (!np_live_available() && !np_ui_menu_shot())) {
        hitz_online_reset();
        return 0;
    }
    hitz_online.visible = 1;
    u32 confirm = HOST_PAD_A | HOST_PAD_START;
    u32 keys = pad->buttons;
    if (pad->x < -64) keys |= HOST_PAD_LEFT;
    if (pad->x > 64) keys |= HOST_PAD_RIGHT;
    u32 pressed = keys & ~hitz_online.held;
    hitz_online.held = keys;
    hitz_online.consumed &= keys;
    pad->buttons &= ~hitz_online.consumed;
    int over = m && m->x >= ONLINE_X && m->x < ONLINE_X + ONLINE_W &&
                    m->y >= ONLINE_Y && m->y < ONLINE_Y + ONLINE_H;
    int click = over && (m->pressed & 1);
    if (m && (m->dx || m->dy || m->pressed || m->wheel)) hitz_online.focused = over;
    if (pressed & HOST_PAD_LEFT) hitz_online.focused = 1;
    if (m && (m->pressed & 2) && over) {
        hitz_online.focused = 0;
        return 1;
    }
    if (pressed & (HOST_PAD_RIGHT | HOST_PAD_UP | HOST_PAD_DOWN) || abs(pad->y) > 64 || (m && m->wheel))
        hitz_online.focused = 0;
    pad->buttons &= ~(HOST_PAD_LEFT | HOST_PAD_RIGHT | HOST_PAD_Y);
    if (hitz_online.focused) {
        accept_at = 0;
        hover = -1;
        pad->buttons &= ~confirm;
        if (pressed & HOST_PAD_B) {
            hitz_online.focused = 0;
            pad->buttons &= ~HOST_PAD_B;
        }
    }
    if (click || (pressed & HOST_PAD_Y) || (hitz_online.focused && (pressed & confirm))) {
        accept_at = 0;
        hitz_online.focused = 1;
        hitz_online.consumed |= keys & confirm;
        pad->buttons &= ~confirm;
        port_log("hitz: Online from main menu at %u\n", xbp_frame_number());
        host_open_online();
        return 1;
    }
    return over && !m->wheel;
}

/* Rasterise two local sprites at 3x. A tapered metal arc and outlined
 * lettering follow the silver/white and red/yellow mode states. */
static void hitz_online_art(HDC dc, u32 *bits, int active)
{
    const int w = ONLINE_W * 3, h = ONLINE_H * 3;
    const u32 clear = 0xff00ff;
    for (int i = 0; i < w*h; ++i) bits[i] = clear;
    for (int x = 3; x < w-3; ++x) {
        double t = (double)x / w;
        double arc = sqrt(4*t*(1-t));
        int top = (int)(96 - 84*arc - 16*t);
        int thick = (int)(arc * (58 - 43*t));
        for (int i = 0; i < thick; ++i) {
            double f = (double)i / thick;
            u32 l = (u32)(f < .18 ? 250 : f < .57 ? 225 - 285*(f-.18) : 65 + 340*(f-.57));
            bits[(top+i)*w+x] = active ? (l << 16) | (l/12 << 8) : (l << 16) | (l << 8) | (l+5);
        }
    }
    /* Point to the local selection while the retail list remembers its row. */
    if (active) {
        for (int i = -24; i <= 24; ++i) {
            int edge = 26 - abs(i);
            for (int j = 0; j < edge; ++j) {
                u32 color = j < 4 || j >= edge - 5 ? 0x090910u : 0xffea00u;
                bits[(99+i)*w + 100+j] = color;
                bits[(99+i)*w + w-100-j] = color;
            }
        }
    }
    HFONT font = CreateFontW(-83, 42, 0, 0, FW_HEAVY, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, DEFAULT_PITCH, L"Arial Black");
    HGDIOBJ old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextAlign(dc, TA_CENTER | TA_TOP);
    SetTextColor(dc, RGB(0,0,0));
    for (int dy = -6; dy <= 6; dy += 2)
        for (int dx = -6; dx <= 6; dx += 2)
            if (dx*dx + dy*dy <= 40) TextOutW(dc, w/2 + dx, 40 + dy, L"online", 6);
    SetTextColor(dc, active ? RGB(255,233,0) : RGB(230,232,237));
    TextOutW(dc, w/2, 40, L"online", 6);
    SelectObject(dc, old);
    if (font) DeleteObject(font);
    GdiFlush();
    for (int i = 0; i < w*h; ++i)
        bits[i] = bits[i] == clear ? 0 : bits[i] | 0xff000000u;
}

static int hitz_online_create(void)
{
    D3D11_BLEND_DESC bd = {0};
    D3D11_RENDER_TARGET_BLEND_DESC *rt = &bd.RenderTarget[0];
    rt->BlendEnable = TRUE;
    rt->SrcBlend = rt->SrcBlendAlpha = D3D11_BLEND_ONE;
    rt->DestBlend = rt->DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    rt->BlendOp = rt->BlendOpAlpha = D3D11_BLEND_OP_ADD;
    rt->RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(ID3D11Device_CreateBlendState(g_gfx.dev, &bd, &hitz_online.blend))) return 0;
    HDC dc = CreateCompatibleDC(NULL);
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = ONLINE_W*3;
    info.bmiHeader.biHeight = -ONLINE_H*3;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void *bits = NULL;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    if (dc && bitmap && bits) {
        HGDIOBJ old = SelectObject(dc, bitmap);
        D3D11_TEXTURE2D_DESC d = {0};
        d.Width = ONLINE_W*3;
        d.Height = ONLINE_H*3;
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.Usage = D3D11_USAGE_IMMUTABLE;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data = {bits, d.Width * 4, 0};
        for (int i = 0; i < 2; ++i) {
            ID3D11Texture2D *tex = NULL;
            hitz_online_art(dc, bits, i);
            if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, &data, &tex))) break;
            ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)tex, NULL, &hitz_online.image[i]);
            ID3D11Texture2D_Release(tex);
        }
        SelectObject(dc, old);
    }
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
    if (hitz_online.image[0] && hitz_online.image[1]) return 1;
    hitz_online_release();
    return 0;
}

static void hitz_online_draw(void)
{
    if (!hitz_online.visible || xbp_net_active() || xbp_state_loading) return;
    u32 page = hitz_page();
    if (!page || rd32(page) != HITZ_MAIN) return;
    if (!hitz_online.blend && !hitz_online_create()) return;
    xbp_local_sprite(hitz_online.image[hitz_online.focused], hitz_online.blend, ONLINE_X, ONLINE_Y, ONLINE_W, ONLINE_H);
}
