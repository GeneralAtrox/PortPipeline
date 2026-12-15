/* The disc's menu art and lettering. Media\scroll\*_tex.bin are texture packs: magic, count, descriptor offsets,
 * palette offsets; a descriptor is an Xbox D3DTexture (data offset at +4, format word at +12). DXT5 blocks go to the
 * GPU as they are; the swizzled P8 and A8R8G8B8 are straightened first. The font's characters and widths are the
 * executable's own tables, read from the loaded image. */
enum { PCO_T_WHITE, PCO_T_VS, PCO_T_SAVE, PCO_T_WINDOW, PCO_T_HINTS, PCO_T_FONT, PCO_T_PLATE, PCO_TEXTURES };
static const struct { const char *path; u32 index; } pco_sources[] = {
    {NULL, 0},
    {"Media\\scroll\\vs_mode2_tex.bin", 0},
    {"Media\\scroll\\save_load_tex.bin", 0},
    {"Media\\scroll\\common_2d_tex.bin", 1},
    {"Media\\scroll\\scr_common_tex.bin", 0},
    {"Media\\scroll\\ascii_font_sys_tex.bin", 0},
    {"Media\\scroll\\title_tex.bin", 0},
};
typedef struct PcoTex {
    u8 *data;
    u32 w, h, pitch;
    DXGI_FORMAT format;
    ID3D11ShaderResourceView *srv;
} PcoTex;
static PcoTex pco_tex[PCO_TEXTURES];
static struct { u16 glyph[128]; u8 left[128], width[128]; } pco_font;
static int pco_loaded; /* 1 loaded, -1 the disc's art could not be read */

static u32 pco_u32(const u8 *p)
{
    u32 v;
    memcpy(&v, p, 4);
    return v;
}

/* Xbox swizzled order: the address bits of x and y interleaved, the longer side's extra bits on top. */
static u32 pco_swizzled(u32 x, u32 y, u32 w, u32 h)
{
    u32 at = 0, out = 1, bit = 1;
    while (bit < w || bit < h) {
        if (bit < w) at |= (x & bit) ? out : 0, out <<= 1;
        if (bit < h) at |= (y & bit) ? out : 0, out <<= 1;
        bit <<= 1;
    }
    return at;
}

static int pco_texture(PcoTex *t, const u8 *pack, u32 size, u32 index)
{
    if (size < 16 || (pco_u32(pack) != 0x80000101u && pco_u32(pack) != 0x80000102u)) return 0;
    u32 count = pco_u32(pack + 4);
    if (index >= count || count > 64 || 8u + 8u * count > size) return 0;
    u32 at = pco_u32(pack + 8 + 4 * index);
    if (at > size || size - at < 20) return 0;
    u32 data = pco_u32(pack + at + 4), word = pco_u32(pack + at + 12);
    u32 format = word >> 8 & 0xffu, w = 1u << (word >> 20 & 15u), h = 1u << (word >> 24 & 15u);
    if (w > 2048 || h > 2048 || data > size) return 0;
    u32 bytes = format == 0x0f ? (w / 4) * (h / 4) * 16u : format == 0x0b ? w * h : format == 0x06 ? w * h * 4u : 0;
    if (!bytes || size - data < bytes) return 0;
    const u8 *src = pack + data, *palette = NULL;
    if (format == 0x0b) {
        u32 p = pco_u32(pack + 8 + 4 * count + 4 * index);
        if (p > size || size - p < 64 + 1024) return 0;
        palette = pack + p + 64;
    }
    t->w = w, t->h = h;
    t->format = format == 0x0f ? DXGI_FORMAT_BC3_UNORM : DXGI_FORMAT_B8G8R8A8_UNORM;
    t->pitch = format == 0x0f ? w * 4u : w * 4u;
    t->data = (u8 *)malloc(format == 0x0f ? bytes : (size_t)w * h * 4u);
    if (!t->data) return 0;
    if (format == 0x0f) memcpy(t->data, src, bytes);
    else
        for (u32 y = 0; y < h; y++)
            for (u32 x = 0; x < w; x++) {
                u32 from = pco_swizzled(x, y, w, h);
                memcpy(t->data + (y * w + x) * 4u, palette ? palette + src[from] * 4u : src + from * 4u, 4);
            }
    return 1;
}

/* One texel of a DXT5 texture as B, G, R, A. */
static void pco_texel(const PcoTex *t, u32 x, u32 y, u8 out[4])
{
    const u8 *b = t->data + ((y / 4) * (t->w / 4) + x / 4) * 16u;
    u32 k = (y & 3u) * 4u + (x & 3u), a0 = b[0], a1 = b[1];
    u64 alpha = 0;
    memcpy(&alpha, b + 2, 6);
    u32 ai = (u32)(alpha >> (3 * k)) & 7u;
    u32 a = ai == 0 ? a0 : ai == 1 ? a1 : a0 > a1 ? ((8 - ai) * a0 + (ai - 1) * a1) / 7
            : ai == 6 ? 0 : ai == 7 ? 255 : ((6 - ai) * a0 + (ai - 1) * a1) / 5;
    u32 c0 = b[8] | (u32)b[9] << 8, c1 = b[10] | (u32)b[11] << 8, ci = pco_u32(b + 12) >> (2 * k) & 3u;
    u32 p[2][3] = {{(c0 & 31) * 255 / 31, (c0 >> 5 & 63) * 255 / 63, (c0 >> 11) * 255 / 31},
                   {(c1 & 31) * 255 / 31, (c1 >> 5 & 63) * 255 / 63, (c1 >> 11) * 255 / 31}};
    for (int i = 0; i < 3; i++)
        out[i] = (u8)(ci == 0 ? p[0][i] : ci == 1 ? p[1][i] : ci == 2 ? (2 * p[0][i] + p[1][i]) / 3
                                                                      : (p[0][i] + 2 * p[1][i]) / 3);
    out[3] = (u8)a;
}

/* ONLINE is lettered with the disc's own button glyphs, cut from OPTION, LOAD GAME and VS MODE along their slant.
 * The plate is OPTION's with its word painted out. Rows 0..39 the normal button, 40..79 the selected one. */
static int pco_plate(PcoTex *plate, const PcoTex *title)
{
    static const struct { u16 x, y, sel_x, sel_y, from, to; } glyph[6] = {
        {640, 256, 832, 336, 63, 77},   {640, 256, 832, 336, 114, 127}, {640, 216, 832, 296, 46, 52},
        {640, 256, 832, 336, 95, 99},   {640, 256, 832, 336, 114, 127}, {640, 296, 832, 376, 125, 132},
    };
    if (title->w < 1024 || title->h < 416 || title->format != DXGI_FORMAT_BC3_UNORM) return 0;
    plate->w = 192, plate->h = 80, plate->pitch = 192 * 4, plate->format = DXGI_FORMAT_B8G8R8A8_UNORM;
    plate->data = (u8 *)malloc(192u * 80u * 4u);
    if (!plate->data) return 0;
    for (u32 state = 0; state < 2; state++) {
        u32 ox = state ? 832 : 640, oy = state ? 336 : 256;
        u8 *out = plate->data + state * 40u * plate->pitch, pill[4];
        pco_texel(title, ox + 45, oy + 16, pill);
        for (u32 y = 0; y < 40; y++)
            for (u32 x = 0; x < 192; x++) {
                pco_texel(title, ox + x, oy + y, out + (y * 192 + x) * 4);
                if (x >= 44 && x < 150 && y >= 7 && y < 27) memcpy(out + (y * 192 + x) * 4, pill, 4);
            }
        u32 at = 65;
        for (int g = 0; g < 6; g++) {
            u32 gx = state ? glyph[g].sel_x : glyph[g].x, gy = state ? glyph[g].sel_y : glyph[g].y;
            for (u32 y = 7; y < 27; y++) {
                int slant = (int)floorf(0.17f * (20.f - (f32)y) + 0.5f);
                for (u32 u = glyph[g].from; u < glyph[g].to; u++) {
                    u8 px[4];
                    pco_texel(title, gx + u + (u32)slant, gy + y, px);
                    memcpy(out + (y * 192 + at + (u - glyph[g].from) + (u32)slant) * 4, px, 4);
                }
            }
            at += (u32)(glyph[g].to - glyph[g].from) + 1u;
        }
    }
    return 1;
}

/* The game's characters are Shift-JIS, full width; ASCII is looked up through them. The atlas draws the game's own
 * symbols in some slots (its U+2010 is a kanji), so only slots that show their own character are taken. */
static int pco_font_load(void)
{
    enum { CHARS = 1024 };
    const u8 *text = xbp_ram(rd32(0x27f114), CHARS), *metrics = xbp_ram(0x1c3fb0, 0x184 * 2);
    wchar_t wide[CHARS];
    if (!text || !metrics) return 0;
    int n = MultiByteToWideChar(932, 0, (const char *)text, CHARS, wide, CHARS);
    int found = 0;
    for (int i = 0; i < n && i < 0x184; i++) {
        u32 c = wide[i];
        u32 a = c >= 0xff01 && c <= 0xff5e ? c - 0xfee0 : c == 0x3000 ? ' ' : c == 0x2019 ? '\'' : c == 0x201d ? '"' : 0;
        if (!a || a > 127 || a == '#' || a == '$' || a == '<' || a == '>' || pco_font.width[a]) continue;
        pco_font.glyph[a] = (u16)i;
        pco_font.left[a] = metrics[i * 2];
        pco_font.width[a] = metrics[i * 2 + 1];
        found++;
    }
    return found > 60;
}

/* Once, at the first screen: all of it, or none of it is drawn. */
static int pco_load(void)
{
    if (pco_loaded) return pco_loaded > 0;
    pco_loaded = 1;
    PcoTex title = {0};
    for (int i = PCO_T_VS; i < PCO_TEXTURES; i++) {
        u32 size = 0;
        u8 *pack = xbp_disc_slurp(pco_sources[i].path, &size);
        PcoTex *t = i == PCO_T_PLATE ? &title : &pco_tex[i];
        if (!pack || !pco_texture(t, pack, size, pco_sources[i].index)) {
            port_log("phantom crash online: the disc's %s could not be read\n", pco_sources[i].path);
            pco_loaded = -1;
        }
        free(pack);
    }
    if (pco_loaded > 0 && (!pco_plate(&pco_tex[PCO_T_PLATE], &title) || !pco_font_load())) {
        port_log("phantom crash online: the disc's lettering could not be read\n");
        pco_loaded = -1;
    }
    free(title.data);
    PcoTex *white = &pco_tex[PCO_T_WHITE];
    if ((white->data = (u8 *)malloc(4)) == NULL) pco_loaded = -1;
    else memset(white->data, 255, 4);
    white->w = white->h = 1, white->pitch = 4, white->format = DXGI_FORMAT_B8G8R8A8_UNORM;
    return pco_loaded > 0;
}

static void pco_release_views(void)
{
    for (int i = 0; i < PCO_TEXTURES; i++) {
        if (pco_tex[i].srv) ID3D11ShaderResourceView_Release(pco_tex[i].srv);
        pco_tex[i].srv = NULL;
    }
}

static void pco_unload(void)
{
    pco_release_views();
    for (int i = 0; i < PCO_TEXTURES; i++) {
        free(pco_tex[i].data);
        pco_tex[i].data = NULL;
    }
    memset(&pco_font, 0, sizeof pco_font);
    pco_loaded = 0;
}

static ID3D11ShaderResourceView *pco_view(int id)
{
    PcoTex *t = &pco_tex[id];
    if (t->srv || !t->data) return t->srv;
    D3D11_TEXTURE2D_DESC desc = {0};
    desc.Width = t->w, desc.Height = t->h;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = t->format;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init = {0};
    init.pSysMem = t->data;
    init.SysMemPitch = t->pitch;
    ID3D11Texture2D *tex = NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &desc, &init, &tex))) return NULL;
    if (FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)tex, NULL, &t->srv))) t->srv = NULL;
    ID3D11Texture2D_Release(tex);
    return t->srv;
}
