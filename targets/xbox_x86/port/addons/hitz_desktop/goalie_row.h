/* LOCK GOALIE under ADVANCED OPTIONS on the game's own Game Options screen. The screen's rows are package data, so
 * this row is drawn here: it takes the pad when the list passes it, and while it has the focus it paints ADVANCED's
 * label unlit (the game recolours its own text every frame) and hides that row's arrows. It edits like the screen does: A keeps the draft, B drops it, X sets the default (off).
 * Offline only; a room uses the add-on choice its players agreed on. */
#define HITZ_OPTIONS 0x2c3f78u   /* the screen's vtable (its handler is 0xee050) */
#define HITZ_OPTION_FOCUS 0x128  /* 0 game speed .. 7 advanced options */
#define HITZ_LAST_ROW 7u
#define HITZ_HIDE 0x2bfbd8u      /* the screen's "HIDE" and "SHOW" script names */
#define HITZ_SHOW 0x2bfe74u
enum { ROW_X = 56, ROW_Y = 320, ROW_W = 528, ROW_H = 27, ROW_SCALE = 3, ROW_SETTLE = 20, ROW_COVER = 4 };

static struct {
    int shown, focus, draft, dimmed; /* dimmed: ADVANCED's arrows are hidden while ours has the focus */
    u32 since, held, consumed;
    ID3D11ShaderResourceView *image[5]; /* focus * 2 + on, then ADVANCED unlit */
    ID3D11BlendState *blend;
} hitz_row_ui;

static void hitz_row_reset(void)
{
    hitz_row_ui.shown = hitz_row_ui.focus = hitz_row_ui.dimmed = 0;
    hitz_row_ui.held = hitz_row_ui.consumed = 0;
}

static void hitz_row_release(void)
{
    for (int i = 0; i <= ROW_COVER; ++i)
        if (hitz_row_ui.image[i]) ID3D11ShaderResourceView_Release(hitz_row_ui.image[i]);
    if (hitz_row_ui.blend) ID3D11BlendState_Release(hitz_row_ui.blend);
    memset(&hitz_row_ui, 0, sizeof hitz_row_ui);
}

/* The port menu's own setter: the pick is recorded and applies at the next pad read. */
static void hitz_row_commit(void)
{
    unsigned n;
    const PortMenuItem *items = port_addons_menu(&n);
    for (unsigned i = 0; i < n; ++i) {
        if (strcmp(port_addon_info(i)->name, HITZ_LOCK_NAME)) continue;
        int on = hitz_row_ui.draft;
        if (on == port_addon_enabled(HITZ_LOCK_NAME) || (items[i].available && !items[i].available())) return;
        items[i].set(on);
        port_setting_set(items[i].setting, on ? "on" : "off");
        port_log("hitz: Lock goalie %s from Game Options at %u\n", on ? "on" : "off", xbp_frame_number());
        return;
    }
}

static int hitz_row_page(u32 page)
{
    if (page && rd32(page) == HITZ_OPTIONS && xbp_ram(page, HITZ_OPTION_FOCUS + 4)) return 1;
    hitz_row_reset();
    return 0;
}

/* A click on the row toggles it and is not passed on as the screen's Accept. */
static int hitz_row_click(u32 page, const PgNativeMouse *m)
{
    if (!hitz_row_page(page) || !hitz_row_ui.shown || !(m->pressed & 1)) return 0;
    if (m->x < ROW_X || m->x >= ROW_X + ROW_W || m->y < ROW_Y || m->y >= ROW_Y + ROW_H) return 0;
    hitz_row_ui.draft ^= 1;
    return 1;
}

static void hitz_row_pad(u32 page, HostPad *pad)
{
    if (!hitz_row_page(page)) return;
    /* The stick moves this list like the d-pad; one input form keeps the focus rules simple. */
    u32 keys = pad->buttons;
    if (pad->x < -64) keys |= HOST_PAD_LEFT;
    if (pad->x > 64) keys |= HOST_PAD_RIGHT;
    if (pad->y < -64) keys |= HOST_PAD_UP;
    if (pad->y > 64) keys |= HOST_PAD_DOWN;
    u32 directions = HOST_PAD_LEFT | HOST_PAD_RIGHT | HOST_PAD_UP | HOST_PAD_DOWN;
    pad->buttons = keys;
    pad->x = pad->y = 0;
    if (!hitz_row_ui.shown) { /* buttons still down from the previous screen are not presses */
        hitz_row_ui.shown = 1;
        hitz_row_ui.since = xbp_frame_number();
        hitz_row_ui.draft = port_addon_enabled(HITZ_LOCK_NAME);
        hitz_row_ui.held = keys;
        return;
    }
    u32 pressed = keys & ~hitz_row_ui.held;
    hitz_row_ui.held = keys;
    hitz_row_ui.consumed &= keys;
    pad->buttons &= ~hitz_row_ui.consumed;
    u32 row = rd32(page + HITZ_OPTION_FOCUS);
    if (!hitz_row_ui.focus) {
        if ((pressed & HOST_PAD_DOWN) && row == HITZ_LAST_ROW) {
            hitz_row_ui.focus = 1;
            pad->buttons &= ~HOST_PAD_DOWN;
        } else if ((pressed & HOST_PAD_UP) && row == 0) {
            hitz_row_ui.focus = 1; /* the list still wraps to its last row, under ours */
            hitz_row_ui.consumed |= HOST_PAD_UP;
        }
    } else {
        pad->buttons &= ~directions;
        if (pressed & HOST_PAD_UP) {
            hitz_row_ui.focus = 0;
            hitz_row_ui.consumed |= HOST_PAD_UP;
        } else if (pressed & HOST_PAD_DOWN) {
            hitz_row_ui.focus = 0; /* the list wraps on from its last row */
            pad->buttons |= HOST_PAD_DOWN;
            hitz_row_ui.consumed |= HOST_PAD_DOWN;
        } else if (pressed & (HOST_PAD_LEFT | HOST_PAD_RIGHT))
            hitz_row_ui.draft ^= 1;
    }
    if (pressed & HOST_PAD_X) hitz_row_ui.draft = 0;
    if (pressed & HOST_PAD_B) hitz_row_ui.draft = port_addon_enabled(HITZ_LOCK_NAME);
    if (pressed & HOST_PAD_A) hitz_row_commit();
}

/* 1 to dim ADVANCED this tick, -1 to give its highlight back, 0 to leave it. Recorded with the frame's events. */
static int hitz_row_dim(u32 page)
{
    if (!page || rd32(page) != HITZ_OPTIONS) return 0;
    if (hitz_row_ui.focus && rd32(page + HITZ_OPTION_FOCUS) == HITZ_LAST_ROW) return 1;
    return hitz_row_ui.focus ? 0 : -1;
}

static u32 hitz_button(XbCpu *call, u32 page, const char *name)
{
    u32 esp = call->esp;
    call->esp -= 16;
    u32 text = call->esp;
    for (u32 i = 0; i < 16; ++i) wr8(text + i, (u8)(i <= strlen(name) ? name[i] : 0));
    call->ecx = page;
    u32 button = xbp_guest_call(call, 0xce180, 1, &text);
    call->esp = esp;
    return button && xbp_ram(button, 0x54) ? button : 0;
}

static void hitz_row_highlight(XbCpu *cpu, u32 page, int dim)
{
    if (!dim || (dim > 0) == hitz_row_ui.dimmed || !page || rd32(page) != HITZ_OPTIONS) return;
    hitz_row_ui.dimmed = dim > 0;
    XbCpu call = *cpu;
    u32 name = dim > 0 ? HITZ_HIDE : HITZ_SHOW;
    u32 script = xbp_guest_call(&call, 0x172650, 1, &name);
    static const char *const arrows[] = {"LEFT 8", "RIGHT 8"};
    for (int i = 0; i < 2; ++i) {
        u32 arrow = hitz_button(&call, page, arrows[i]);
        if (!arrow) continue;
        call.ecx = arrow;
        xbp_guest_call(&call, 0x178760, 1, &script);
    }
}

/* Label and value in the screen's colours, outlined like its own lettering; 3x for a clean downscale. */
static void hitz_row_text(HDC dc, int x, int y, int rim, COLORREF color, const WCHAR *text)
{
    SetTextColor(dc, RGB(0, 0, 0));
    for (int dy = -rim; dy <= rim; ++dy)
        for (int dx = -rim; dx <= rim; ++dx)
            if (dx * dx + dy * dy <= rim * rim) TextOutW(dc, x + dx, y + dy, text, (int)wcslen(text));
    SetTextColor(dc, color);
    TextOutW(dc, x, y, text, (int)wcslen(text));
}

static void hitz_row_art(HDC dc, u32 *bits, int kind)
{
    const int cover = kind == ROW_COVER, focus = !cover && kind >> 1, on = kind & 1;
    const int w = ROW_W * ROW_SCALE, h = ROW_H * ROW_SCALE, top = 4 * ROW_SCALE;
    const u32 clear = 0xff00ff;
    for (int i = 0; i < w * h; ++i) bits[i] = clear;
    HFONT label = CreateFontW(-19 * ROW_SCALE, cover ? 10 * ROW_SCALE : 21 * ROW_SCALE / 2, 0, 0, FW_HEAVY, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, DEFAULT_PITCH, L"Arial Black");
    HFONT value = CreateFontW(-19 * ROW_SCALE, 12 * ROW_SCALE, 0, 0, FW_HEAVY, TRUE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, DEFAULT_PITCH, L"Arial Black");
    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ old = SelectObject(dc, label);
    SetTextAlign(dc, TA_LEFT | TA_TOP);
    /* The cover's wider rim hides the lit letters under it without a box, which would show on the pause panel. */
    hitz_row_text(dc, (71 - ROW_X) * ROW_SCALE, top, cover ? 8 : ROW_SCALE,
                  focus ? RGB(232, 222, 0) : RGB(255, 255, 255), cover ? L"ADVANCED OPTIONS:" : L"LOCK GOALIE:");
    SelectObject(dc, value);
    SetTextAlign(dc, TA_CENTER | TA_TOP);
    if (!cover) hitz_row_text(dc, (441 - ROW_X) * ROW_SCALE, top, ROW_SCALE, RGB(0, 220, 222), on ? L"ON" : L"OFF");
    SelectObject(dc, old);
    if (label) DeleteObject(label);
    if (value) DeleteObject(value);
    GdiFlush();
    for (int i = 0; i < w * h; ++i)
        bits[i] = bits[i] == clear ? 0 : bits[i] | 0xff000000u;
    if (!focus) return;
    /* The list's value arrows: yellow triangles with a dark rim. */
    const int mid = h / 2, half = 11 * ROW_SCALE, width = 12 * ROW_SCALE;
    for (int side = 0; side < 2; ++side) {
        int tip = ((side ? 574 : 309) - ROW_X) * ROW_SCALE, step = side ? -1 : 1;
        for (int i = 0; i < width; ++i) {
            int reach = half * i / width;
            for (int j = -reach; j <= reach; ++j)
                bits[(mid + j) * w + tip + step * i] =
                    abs(j) > reach - ROW_SCALE || i > width - ROW_SCALE ? 0xff101010u : 0xfffff000u;
        }
    }
}

static int hitz_row_create(void)
{
    D3D11_BLEND_DESC bd = {0};
    D3D11_RENDER_TARGET_BLEND_DESC *rt = &bd.RenderTarget[0];
    rt->BlendEnable = TRUE;
    rt->SrcBlend = rt->SrcBlendAlpha = D3D11_BLEND_ONE;
    rt->DestBlend = rt->DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    rt->BlendOp = rt->BlendOpAlpha = D3D11_BLEND_OP_ADD;
    rt->RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(ID3D11Device_CreateBlendState(g_gfx.dev, &bd, &hitz_row_ui.blend))) return 0;
    HDC dc = CreateCompatibleDC(NULL);
    BITMAPINFO info = {0};
    info.bmiHeader.biSize = sizeof info.bmiHeader;
    info.bmiHeader.biWidth = ROW_W * ROW_SCALE;
    info.bmiHeader.biHeight = -ROW_H * ROW_SCALE;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void *bits = NULL;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
    int made = 0;
    if (dc && bitmap && bits) {
        HGDIOBJ old = SelectObject(dc, bitmap);
        D3D11_TEXTURE2D_DESC d = {0};
        d.Width = ROW_W * ROW_SCALE;
        d.Height = ROW_H * ROW_SCALE;
        d.MipLevels = d.ArraySize = d.SampleDesc.Count = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.Usage = D3D11_USAGE_IMMUTABLE;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data = {bits, d.Width * 4, 0};
        for (; made <= ROW_COVER; ++made) {
            ID3D11Texture2D *tex = NULL;
            hitz_row_art(dc, bits, made);
            if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &d, &data, &tex))) break;
            ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)tex, NULL, &hitz_row_ui.image[made]);
            ID3D11Texture2D_Release(tex);
            if (!hitz_row_ui.image[made]) break;
        }
        SelectObject(dc, old);
    }
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
    if (made > ROW_COVER) return 1;
    hitz_row_release();
    return 0;
}

static void hitz_row_draw(void)
{
    if (!hitz_row_ui.shown || xbp_net_active() || xbp_state_loading) return;
    u32 page = hitz_page();
    /* The panel slides in; the row appears once it has arrived. */
    if (!page || rd32(page) != HITZ_OPTIONS || xbp_frame_number() - hitz_row_ui.since < ROW_SETTLE) return;
    if (!hitz_row_ui.blend && !hitz_row_create()) return;
    xbp_local_sprite(hitz_row_ui.image[hitz_row_ui.focus * 2 + hitz_row_ui.draft], hitz_row_ui.blend,
                     ROW_X, ROW_Y, ROW_W, ROW_H);
    if (hitz_row_ui.focus && rd32(page + HITZ_OPTION_FOCUS) == HITZ_LAST_ROW)
        xbp_local_sprite(hitz_row_ui.image[ROW_COVER], hitz_row_ui.blend, ROW_X, ROW_Y - ROW_H, ROW_W, ROW_H);
}
