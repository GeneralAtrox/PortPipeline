/* The disc's own menu art and lettering. Fe\fonts.cmn and Fe\images.cmn are RLTE archives (entries raw or LZSS) of
 * gmIX textures, linear DXT1 or DXT3; a font entry has its glyph and kerning tables before its texture. The blocks
 * stay in memory, so the textures can be made again on a new device. */
enum {
    HOU_I_WHITE, HOU_I_BLACK, HOU_I_TOP, HOU_I_BOTTOM, HOU_I_HORIZ, HOU_I_SIDE, HOU_I_FRAME, HOU_I_GLOW,
    HOU_I_CURSOR, HOU_I_ACCEPT, HOU_I_BACK, HOU_I_X, HOU_I_Y, HOU_I_PAD1, HOU_I_PAD2, HOU_I_PAD3, HOU_I_PAD4,
    HOU_F_TITLE, HOU_F_BOLD, HOU_F_ITALIC, HOU_F_FIXED, HOU_TEXTURES
};
static const char *const hou_names[HOU_TEXTURES] = {
    "", "polygon_black.tga", "main_top_corner.tga", "main_bottom_corner.tga", "main_horizontal.tga",
    "main_side.tga", "orb_frame.tga", "orb_hilight.tga", "cursor_small_yellow.tga", "accept_button.tga",
    "back_button.tga", "secondary_button.tga", "secondary_2.tga", "controller_1.tga", "controller_2.tga",
    "controller_3.tga", "controller_4.tga", "title_18.tga", "med_bold_16.tga", "med_ital_15.tga", "fixed_scroll.tga"
};
typedef struct HouTex {
    u8 *blocks;
    u32 w, h, pitch;
    DXGI_FORMAT format;
    u64 hash; /* the kit's identity of a guest texture, so a picture replacement matches it */
    ID3D11ShaderResourceView *srv;
} HouTex;
static HouTex hou_tex[HOU_TEXTURES];

typedef struct HouGlyph { u16 ch, kerns; f32 x, y, w, h, advance, offset; u32 first; } HouGlyph;
_Static_assert(sizeof(HouGlyph) == 32, "font glyph record");
typedef struct HouKern { u32 after; f32 adjust; } HouKern;
typedef struct HouFont { HouGlyph glyph[96]; HouKern kern[128]; u32 glyphs, kerns; } HouFont;
static HouFont hou_fonts[HOU_TEXTURES - HOU_F_TITLE];
static int hou_loaded; /* 1 loaded, -1 the disc's art could not be read */

static u32 hou_u32(const u8 *p)
{
    u32 v;
    memcpy(&v, p, 4);
    return v;
}

static u64 hou_hash(const u8 *p, u32 n)
{
    u64 h = 0xCBF29CE484222325ull, word;
    u32 i = 0;
    for (; i + 8 <= n; i += 8) {
        memcpy(&word, p + i, 8);
        h = (h ^ word) * 0x100000001B3ull;
    }
    for (; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

/* Big-endian 16-bit flag words, low bit first: 0 a literal, 1 a (length, ring position) pair. */
static u8 *hou_lzss(const u8 *in, u32 in_size, u32 size)
{
    u8 *out = (u8 *)malloc(size ? size : 1u), ring[4096] = {0};
    u32 i = 0, at = 0, cursor = 0, flags = 1;
    if (!out) return NULL;
    while (at < size) {
        if (flags == 1) {
            if (i + 2 > in_size) break;
            flags = ((u32)in[i] << 8) | in[i + 1] | 0x10000u;
            i += 2;
        }
        if (!(flags & 1u)) {
            if (i >= in_size) break;
            out[at] = ring[cursor] = in[i++];
            at++, cursor = (cursor + 1u) & 4095u;
        } else {
            if (i + 2 > in_size) break;
            u32 token = in[i], from = ((token & 0xf0u) << 4) | in[i + 1];
            i += 2;
            for (u32 k = (token & 15u) + 3u; k && at < size; k--) {
                u8 v = ring[from];
                from = (from + 1u) & 4095u;
                out[at++] = v;
                ring[cursor] = v;
                cursor = (cursor + 1u) & 4095u;
            }
        }
        flags >>= 1;
    }
    if (at == size) return out;
    free(out);
    return NULL;
}

static void hou_font(HouFont *f, const u8 *t, u32 n)
{
    if (n < 28 || hou_u32(t) != 0x15010u) return;
    u32 glyphs = hou_u32(t + 12), kerns = hou_u32(t + 16), glyph_at = hou_u32(t + 20), kern_at = hou_u32(t + 24);
    if (glyphs > _countof(f->glyph) || kerns > _countof(f->kern) || glyph_at > n || kern_at > n ||
        glyphs * sizeof f->glyph[0] > n - glyph_at || kerns * sizeof f->kern[0] > n - kern_at) return;
    memcpy(f->glyph, t + glyph_at, glyphs * sizeof f->glyph[0]);
    memcpy(f->kern, t + kern_at, kerns * sizeof f->kern[0]);
    f->glyphs = glyphs;
    f->kerns = kerns;
}

static void hou_entry(const u8 *b, u32 n)
{
    const u8 *table = NULL;
    u32 at = 0;
    if (n > 40 && hou_u32(b) == 0x80015011u) {
        table = b + 8;
        at = 16u + hou_u32(b + 12);
    }
    if (at > n || n - at < 32 || memcmp(b + at, "gmIX", 4)) return;
    u32 name_size = hou_u32(b + at + 8);
    if (!name_size || name_size > 64 || n - at < 12 + name_size + 20) return;
    const char *name = (const char *)b + at + 12;
    if (!memchr(name, 0, name_size)) return;
    int id = 1;
    while (id < HOU_TEXTURES && _stricmp(name, hou_names[id])) id++;
    if (id == HOU_TEXTURES || hou_tex[id].blocks) return;
    const u8 *head = b + at + 12 + name_size; /* hash, width, height, format, flags, then the blocks */
    u32 w = hou_u32(head + 4), h = hou_u32(head + 8), format = hou_u32(head + 12);
    int dxt1 = format == 0x44585431u;
    if ((!dxt1 && format != 0x44585433u) || !w || !h || w > 512 || h > 512) return;
    u32 pitch = (w + 3) / 4 * (dxt1 ? 8u : 16u), bytes = pitch * ((h + 3) / 4);
    HouTex *t = &hou_tex[id];
    if ((u32)(b + n - head) - 20 < bytes || (t->blocks = (u8 *)malloc(bytes)) == NULL) return;
    memcpy(t->blocks, head + 20, bytes);
    t->w = w, t->h = h, t->pitch = pitch;
    t->format = dxt1 ? DXGI_FORMAT_BC1_UNORM : DXGI_FORMAT_BC2_UNORM;
    t->hash = hou_hash(t->blocks, bytes);
    if (table && id >= HOU_F_TITLE) hou_font(&hou_fonts[id - HOU_F_TITLE], table, (u32)(b + n - table));
}

static void hou_archive(const char *path)
{
    u32 size = 0;
    u8 *data = xbp_disc_slurp(path, &size);
    if (data && size >= 32 && !memcmp(data, "RLTE", 4)) {
        u32 count = hou_u32(data + 8);
        for (u32 i = 0; i < count && 32u + 16u * (i + 1u) <= size; i++) {
            const u8 *e = data + 32 + 16 * i; /* name hash, offset, size, packed size (0: raw) */
            u32 off = hou_u32(e + 4), len = hou_u32(e + 8), packed = hou_u32(e + 12);
            if (off >= size || (packed ? packed : len) > size - off) continue;
            u8 *body = packed ? hou_lzss(data + off, packed, len) : NULL;
            if (packed && !body) continue;
            hou_entry(body ? body : data + off, len);
            free(body);
        }
    }
    free(data);
}

/* Once, at the first screen: all of it, or none of it is drawn. */
static int hou_load(void)
{
    static const u8 white[16] = {255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 0, 0, 0, 0};
    if (hou_loaded) return hou_loaded > 0;
    hou_loaded = 1;
    hou_archive("Fe\\fonts.cmn");
    hou_archive("Fe\\images.cmn");
    HouTex *t = &hou_tex[HOU_I_WHITE];
    if ((t->blocks = (u8 *)malloc(sizeof white)) != NULL) memcpy(t->blocks, white, sizeof white);
    t->w = t->h = 4, t->pitch = 16, t->format = DXGI_FORMAT_BC2_UNORM;
    for (int i = 0; i < HOU_TEXTURES; i++)
        if (!hou_tex[i].blocks || (i >= HOU_F_TITLE && !hou_fonts[i - HOU_F_TITLE].glyphs)) {
            port_log("hitz online: the disc's %s could not be read\n", i ? hou_names[i] : "white");
            hou_loaded = -1;
        }
    return hou_loaded > 0;
}

static void hou_release_views(void)
{
    for (int i = 0; i < HOU_TEXTURES; i++) {
        if (hou_tex[i].srv) ID3D11ShaderResourceView_Release(hou_tex[i].srv);
        hou_tex[i].srv = NULL;
    }
}

static void hou_unload(void)
{
    hou_release_views();
    for (int i = 0; i < HOU_TEXTURES; i++) {
        free(hou_tex[i].blocks);
        hou_tex[i].blocks = NULL;
    }
    memset(hou_fonts, 0, sizeof hou_fonts);
    hou_loaded = 0;
}

static ID3D11ShaderResourceView *hou_view(int id)
{
    HouTex *t = &hou_tex[id];
    if (t->srv || !t->blocks) return t->srv;
    D3D11_TEXTURE2D_DESC desc = {0};
    desc.Width = t->w, desc.Height = t->h;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = t->format;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init = {0};
    init.pSysMem = t->blocks;
    init.SysMemPitch = t->pitch;
    ID3D11Texture2D *tex = NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &desc, &init, &tex))) return NULL;
    if (FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)tex, NULL, &t->srv))) t->srv = NULL;
    ID3D11Texture2D_Release(tex);
    return t->srv;
}

/* A button or this player's controller: hitz_controller_icons' replacement when it is on, else the disc's. */
static ID3D11ShaderResourceView *hou_picture(int id)
{
    ID3D11ShaderResourceView *v = NULL;
    if (xbp_tex_hook) v = xbp_tex_hook(hou_tex[id].hash, hou_tex[id].w, hou_tex[id].h, 0x0e, pad_art_style());
    return v ? v : hou_view(id);
}
