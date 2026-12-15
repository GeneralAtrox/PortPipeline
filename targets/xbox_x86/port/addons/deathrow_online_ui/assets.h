/* PAL v2 .par files are stored ZIP entries with sizes in each local header.
 * Upload BC3 directly. Only the GPU keeps the textures after the first draw. */
enum { DRO_FONT, DRO_BLACK, DRO_GUI, DRO_SLOTS, DRO_BOX, DRO_BUTTONS, DRO_GRID,
       DRO_NET, DRO_HUD, DRO_WHITE, DRO_COUNT };
typedef struct DroTexture {
    u32 w, h;
    ID3D11ShaderResourceView *view;
} DroTexture;
static DroTexture dro_tex[DRO_COUNT];
static int dro_metrics[2][4][256];
static int dro_loaded;

static void dro_release_views(void)
{
    for (int i = 0; i < DRO_COUNT; ++i)
        if (dro_tex[i].view) ID3D11ShaderResourceView_Release(dro_tex[i].view);
    memset(dro_tex, 0, sizeof dro_tex);
    dro_loaded = 0;
}

static ID3D11ShaderResourceView *dro_view(int id) { return dro_tex[id].view; }

static int dro_upload(int id, const void *data, u32 w, u32 h, int bc3)
{
    D3D11_TEXTURE2D_DESC desc = {0};
    desc.Width = w;
    desc.Height = h;
    desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Format = bc3 ? DXGI_FORMAT_BC3_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA initial = {data, w * 4, 0};
    ID3D11Texture2D *texture = NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &desc, &initial, &texture))) return 0;
    DroTexture *t = &dro_tex[id];
    t->w = w;
    t->h = h;
    HRESULT hr = ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)texture, NULL, &t->view);
    ID3D11Texture2D_Release(texture);
    return SUCCEEDED(hr);
}

static u32 dro_u16(const u8 *p) { return p[0] | ((u32)p[1] << 8); }
static u32 dro_u32(const u8 *p) { return dro_u16(p) | (dro_u16(p + 2) << 16); }

static int dro_entry(int id, const u8 *p, u32 n)
{
    if (id >= DRO_COUNT) {
        if (n != sizeof dro_metrics[0]) return 0;
        memcpy(dro_metrics[id - DRO_COUNT], p, n);
        return 1;
    }
    if (id == DRO_GRID) {
        u8 rows[8][32];
        if (n < 274 || p[0] || p[2] != 2 || dro_u32(p + 12) != 0x80008 || p[16] != 32) return 0;
        for (int i = 0; i < 8; ++i) memcpy(rows[i], p + 18 + (p[17] & 32 ? i : 7 - i) * 32, 32);
        return dro_upload(id, rows, 8, 8, 0);
    }
    if (n < 128 || memcmp(p, "DDS ", 4) || memcmp(p + 84, "DXT5", 4)) return 0;
    u32 h = dro_u32(p + 12), w = dro_u32(p + 16);
    if (!w || !h || w > 512 || h > 256 || ((w | h) & 3) || w * h > n - 128) return 0;
    return dro_upload(id, p + 128, w, h, 1);
}

static int dro_archive(const char *path)
{
    static const char *const names[] = {
        "fonts/impact32.dds", "fonts/impactblack32.dds", "GUI/GUI1-TextureXbox.dds",
        "GUI/GUI2-TextureXbox.dds", "GUI/selectionbox.dds", "GUI/GamePadButtons.dds",
        "HUD/grid8x8.tga", "GUI/holo_network.dds", "HUD/HudIntroTexture.dds", NULL,
        "fonts/impact32.fnt", "fonts/impactblack32.fnt"
    };
    u32 size = 0, offset = 0;
    u8 *file = xbp_disc_slurp(path, &size);
    if (!file) return 0;
    int loaded = 0;
    while (size - offset >= 30) {
        const u8 *p = file + offset;
        if (dro_u32(p) != 0x04034b50 || dro_u16(p + 6) || dro_u16(p + 8)) break;
        u32 bytes = dro_u32(p + 18), len = dro_u16(p + 26), head = 30 + len + dro_u16(p + 28);
        if (head > size - offset || bytes > size - offset - head) break;
        if (len > 8 && !memcmp(p + 30, "bda/gfx/", 8)) {
            for (int i = 0; i < (int)_countof(names); ++i)
                if (names[i] && strlen(names[i]) == len - 8 && !memcmp(p + 38, names[i], len - 8))
                    loaded += dro_entry(i, p + head, bytes);
        }
        offset += head + bytes;
    }
    free(file);
    return loaded;
}

static int dro_assets(void)
{
    if (!dro_loaded) {
        const u32 white = 0xffffffff;
        dro_loaded = dro_archive("data/startup.par") == 4 && dro_archive("data/arch6.par") == 7 &&
                     dro_upload(DRO_WHITE, &white, 1, 1, 0) ? 1 : -1;
        if (dro_loaded < 0) port_log("Deathrow: missing online menu art\n");
    }
    return dro_loaded > 0;
}
