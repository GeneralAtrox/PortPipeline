/* Exact single-level BC2 identities from the European release's Fe/images.cmn.
 * Two prompt sets followed by the legacy device catalogue, when present.
 * No guest addresses, disc replacements or writes into the retail cache. */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "present.h"
#include "xbp_d3d.h"
#include "xbp_hook.h"
#include "devices.h"

#define HITZ_OWNER 0x4849434Fu
#define TILE_SIZE 128u
#define TILE_BYTES (TILE_SIZE * TILE_SIZE * 4u)

static const struct {
    u64 hash;
    u32 side;
    const char *label;
} icons[] = {
    {0x54b2b36f76a211afull, 32, "accept"},
    {0x846b470e282f1004ull, 32, "back"},
    {0x353e24244bb65e5eull, 32, "secondary"},
    {0x5e3e7e2e1a7bad25ull, 32, "tertiary_right"},
    {0xfc8dc8ced2d7a91bull, 32, "help"},
    {0x311c76e925833bb1ull, 32, "left_trigger"},
    {0x233eb4598e151c5eull, 32, "right_trigger"},
    {0x23423e9b9f8663ccull, 32, "toggle"},
    {0x13c98123c9b2788cull, 128, "controller_1"},
    {0x87248662ab76c4feull, 128, "controller_2"},
    {0x88ed7e85bfc0364full, 128, "controller_3"},
    {0xb7128b276312faf9ull, 128, "controller_4"}
};
#define ICON_COUNT (sizeof icons / sizeof icons[0])
#define PROMPT_COUNT (2u * ICON_COUNT)
#define TILE_COUNT (PROMPT_COUNT + HITZ_DEVICES)
#define PACK_BYTES (TILE_COUNT * TILE_BYTES)

static ID3D11ShaderResourceView *views[TILE_COUNT];
static int catalogue;
static ID3D11Device *device;
static u8 *pixels;
static int valid = -1;
static unsigned last_style[ICON_COUNT];

static u8 *load_icons(void)
{
    static const wchar_t leaf[] = L"hitz_controller_icons.rgba";
    wchar_t path[1024], *name;
    DWORD n = GetModuleFileNameW(NULL, path, _countof(path));
    FILE *f = NULL;
    char digest[65];
    if (!n || n >= _countof(path) || !(name = wcsrchr(path, L'\\'))) return NULL;
    if ((size_t)(name + 1 - path) + _countof(leaf) > _countof(path)) return NULL;
    memcpy(name + 1, leaf, sizeof leaf);
    if (_wfopen_s(&f, path, L"rb") || !f) return NULL;
    u8 *buf = (u8 *)malloc(PACK_BYTES);
    size_t size = buf ? fread(buf, 1, PACK_BYTES, f) : 0;
    catalogue = size == PACK_BYTES;
    int good = (catalogue || size == PROMPT_COUNT * TILE_BYTES) && fgetc(f) == EOF && !ferror(f)
               && xbp_sha256(buf, size, digest) && !strcmp(digest, MODULE_PACK);
    fclose(f);
    if (!good) return free(buf), NULL;
    return buf;
}

static int icons_available(void)
{
    if (valid < 0) {
        u8 *data = load_icons();
        valid = data != NULL;
        free(data);
    }
    return valid && (!*xbp_disc_digest || !strcmp(xbp_disc_digest, MODULE_XBE));
}

static void discard_icons(void)
{
    for (unsigned i = 0; i < TILE_COUNT; i++) {
        if (views[i]) ID3D11ShaderResourceView_Release(views[i]);
        views[i] = NULL;
    }
    device = NULL;
}

static ID3D11ShaderResourceView *upload_icon(unsigned i)
{
    D3D11_TEXTURE2D_DESC desc = {0};
    ID3D11Texture2D *texture;
    ID3D11ShaderResourceView **view = &views[i];
    D3D11_SUBRESOURCE_DATA data = {pixels + i * TILE_BYTES, TILE_SIZE * 4u, 0};
    desc.Width = desc.Height = TILE_SIZE;
    desc.ArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(ID3D11Device_CreateTexture2D(device, &desc, &data, &texture))) return NULL;
    HRESULT hr = ID3D11Device_CreateShaderResourceView(device, (ID3D11Resource *)texture, NULL, view);
    ID3D11Texture2D_Release(texture);
    return SUCCEEDED(hr) ? *view : NULL;
}

static ID3D11ShaderResourceView *bind_icon(u64 hash, u32 w, u32 h, u32 fmt, int style)
{
    if (fmt != 0x0eu || w != h || (w != 32 && w != 128) || (unsigned)style > 2 || !g_gfx.dev) return NULL;
    for (unsigned i = 0; i < ICON_COUNT; i++) {
        if (icons[i].hash != hash || icons[i].side != w) continue;
        if (device != g_gfx.dev) {
            discard_icons();
            device = g_gfx.dev;
        }
        ID3D11ShaderResourceView *view = NULL;
        unsigned tile = style ? ((unsigned)style - 1) * ICON_COUNT + i : TILE_COUNT;
        if (catalogue && i >= ICON_COUNT - 4 && !forced_style && pad_art_on())
            tile = PROMPT_COUNT + hitz_device(i - (ICON_COUNT - 4));
        if (tile < TILE_COUNT) {
            view = views[tile];
            if (!view) view = upload_icon(tile);
        }
        if (last_style[i] != tile) {
            last_style[i] = tile;
            port_log("hitz_controller_icons: frame %u %s %016llx %ux%u fmt %02x style %d %s\n",
                     xbp_frame_number(), icons[i].label, (unsigned long long)hash, w, h, fmt, style,
                     !view ? "retail" : tile < PROMPT_COUNT ? "replaced" : device_names[tile - PROMPT_COUNT]);
        }
        return view;
    }
    return NULL;
}

static int start_icons(void)
{
    if (strcmp(xbp_disc_digest, MODULE_XBE) || !(pixels = load_icons())) return 0;
    hitz_device_options();
    memset(last_style, 0xff, sizeof last_style);
    if (xbp_tex_hook_add(HITZ_OWNER, bind_icon)) return 1;
    free(pixels);
    pixels = NULL;
    return 0;
}

static void stop_icons(void)
{
    xbp_hook_remove(HITZ_OWNER);
    discard_icons();
    free(pixels);
    pixels = NULL;
}

static const PortAddon hitz_controller_icons = {
    "hitz_controller_icons", "Modern controller icons", "Show each player's device and match button prompts to the active pad", "Input",
    1, PORT_ADDON_LIVE, icons_available, start_icons, stop_icons, NULL
};
