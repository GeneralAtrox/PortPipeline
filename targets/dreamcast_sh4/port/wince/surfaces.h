/* The CE VGA primary and its flip-chain back buffer. Keep pixel data
 * in the guest-visible PVR window. A surface interface is a CE pointer
 * to a vtable, independent of the address of the pixels it describes. */
#ifndef DC_CE_SURFACES_H
#define DC_CE_SURFACES_H
#include "gfx/gfx.h"
#include "pvr.h"

static u32 surface_method(u32 index, const PortTcArgs *args);
enum { FRONT, BACK, BUFFER_COUNT, SURFACE_SLOTS = 48, BUFFER_BYTES = 640 * 480 * 2 };
static u32 surface_objects, surface_refs[BUFFER_COUNT];
static u32 surface_address[BUFFER_COUNT];
static int surface_locked[BUFFER_COUNT];
#pragma data_seg()
#pragma bss_seg()
static ID3D11Texture2D *scanout;
static ID3D11ShaderResourceView *scanout_view;
#include "dc_rewind_region.h"
/* A completed PVR frame already occupies the host frame target. Only
 * transfer pixels back when a DirectDraw caller accesses that buffer. */
static u32 rendered, clear_color;
static u32 end_primitives(void);

static int surface_pixels(u32 which)
{
    if (surface_address[which] != rendered) return 1;
    u8 *dst = port_texture_window(rendered, BUFFER_BYTES);
    if (!dst || !pvr_read_frame(dst, 640, 480)) return 0;
    port_texture_written(rendered, BUFFER_BYTES);
    rendered = 0;
    return 1;
}

static void release_scanout(void)
{
    if (scanout_view) ID3D11ShaderResourceView_Release(scanout_view);
    if (scanout) ID3D11Texture2D_Release(scanout);
    scanout_view = NULL;
    scanout = NULL;
}

/* Copy one 640x480 RGB565 CE scan-out. Keep the VGA image centred at
 * its native aspect when the host requests extra width or height. */
static int show_primary(u32 address)
{
    if (!g_gfx.dev || !gfx_blit_ready()) return 0;
    u32 w = (u32)(640 * g_gfx.wide_k + 0.5f);
    u32 h = (u32)(480 * g_gfx.tall_k + 0.5f);
    if (w < 640 || h < 480 || w > 8192 || h > 8192) return 0;
    D3D11_TEXTURE2D_DESC desc = {0};
    if (scanout) {
        ID3D11Texture2D_GetDesc(scanout, &desc);
        if (desc.Width != w || desc.Height != h) release_scanout();
    }
    if (!scanout) {
        desc.Width = w;
        desc.Height = h;
        desc.MipLevels = desc.ArraySize = 1;
        desc.SampleDesc.Count = 1;
        desc.Format = DXGI_FORMAT_B5G6R5_UNORM;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(ID3D11Device_CreateTexture2D(g_gfx.dev, &desc, NULL, &scanout)) ||
            FAILED(ID3D11Device_CreateShaderResourceView(g_gfx.dev, (ID3D11Resource *)scanout,
                                                        NULL, &scanout_view))) {
            release_scanout();
            return 0;
        }
    }
    D3D11_MAPPED_SUBRESOURCE map;
    if (FAILED(ID3D11DeviceContext_Map(g_gfx.ctx, (ID3D11Resource *)scanout, 0,
                                       D3D11_MAP_WRITE_DISCARD, 0, &map))) return 0;
    if (w != 640 || h != 480) memset(map.pData, 0, (size_t)map.RowPitch * h);
    u8 *dst = (u8 *)map.pData + ((h - 480) / 2u) * map.RowPitch + ((w - 640) / 2u) * 2u;
    const u8 *src = (const u8 *)(uintptr_t)address;
    for (u32 y = 0; y < 480; y++) memcpy(dst + y * map.RowPitch, src + y * 1280, 1280);
    ID3D11DeviceContext_Unmap(g_gfx.ctx, (ID3D11Resource *)scanout, 0);
    gfx_blit(scanout_view);
    return 1;
}

static u32 flip_primary(void)
{
    if (surface_locked[FRONT] || surface_locked[BACK]) return 0x887601aeu;
    if (end_primitives()) return (u32)E_FAIL;
    port_vram_sync();
    gfx_lock();
    int shown = rendered == surface_address[BACK] || show_primary(surface_address[BACK]);
    gfx_unlock();
    if (!shown) {
        port_exit("Windows CE scanout failed", PORT_EXIT_FAILED);
        return (u32)E_FAIL;
    }
    u32 old = surface_address[FRONT];
    surface_address[FRONT] = surface_address[BACK];
    surface_address[BACK] = old;
    port_wait_vblank();
    gfx_present();
    return 0;
}

static u32 create_primary(u32 result)
{
    if (!result || surface_refs[FRONT] || surface_refs[BACK]) return (u32)E_INVALIDARG;
    if (!surface_objects) surface_objects = com_create(BUFFER_COUNT, SURFACE_SLOTS, surface_method);
    if (!surface_objects) return (u32)E_OUTOFMEMORY;
    for (u32 i = 0; i < BUFFER_COUNT; i++) {
        surface_address[i] = 0xa4000000u + i * BUFFER_BYTES;
        u8 *pixels = port_texture_window(surface_address[i], BUFFER_BYTES);
        if (!pixels) return (u32)E_OUTOFMEMORY;
        memset(pixels, 0, BUFFER_BYTES);
        port_texture_written(surface_address[i], BUFFER_BYTES);
        surface_locked[i] = 0;
    }
    surface_refs[FRONT] = 1;
    surface_refs[BACK] = 1; /* attached to the primary until its last Release */
    *(u32 *)ce_span(result, 4) = surface_objects;
    port_log("Windows CE: created RGB565 primary and back buffer in VRAM\n");
    return 0;
}

static u32 surface_caps(u32 which)
{
    /* DDSCAPS_3DDEVICE | VIDEOMEMORY | FLIP | COMPLEX, plus front/back. */
    return 0x6018u | (which == FRONT ? 0x220u : 4u);
}

static u32 describe_surface(u32 which, u32 address, int lock)
{
    if (!address || *(u32 *)ce_span(address, 4) != 124) return (u32)E_INVALIDARG;
    u32 desc[31] = {sizeof desc, 0x100f, 480, 640, 1280};
    if (which == FRONT) {
        desc[1] |= 0x20;
        desc[5] = 1;
    }
    if (lock) {
        if (surface_locked[which]) return 0x887601aeu; /* DDERR_SURFACEBUSY */
        if (which == BACK && end_primitives()) return (u32)E_FAIL;
        if (!surface_pixels(which)) return (u32)E_FAIL;
        surface_locked[which] = 1;
        desc[1] |= 0x800;
        desc[9] = surface_address[which];
    }
    desc[18] = 32;
    desc[19] = 0x40;
    desc[21] = 16;
    desc[22] = 0xf800;
    desc[23] = 0x7e0;
    desc[24] = 0x1f;
    desc[26] = surface_caps(which);
    memcpy(ce_span(address, sizeof desc), desc, sizeof desc);
    return 0;
}

static u32 surface_method(u32 index, const PortTcArgs *args)
{
    const u32 *r = args->r;
    u32 which = index / SURFACE_SLOTS, method = index % SURFACE_SLOTS;
    if (!surface_refs[which] || r[0] != surface_objects + which * 4u) {
        port_exit("invalid DirectDraw surface", PORT_EXIT_FAILED);
        return 0;
    }
    switch (method) {
    case 1: return ++surface_refs[which];
    case 2:
        if (which == FRONT && surface_refs[FRONT] == 1) {
            rendered = 0;
            release_scanout();
            if (surface_refs[BACK]) surface_refs[BACK]--;
        }
        return --surface_refs[which];
    case 5: { /* Blt: whole-surface copy, optional DDBLT_WAIT */
        if (r[1] || r[3] || (args->s[4] & ~0x01000000u)) break;
        u32 other = which == BACK ? FRONT : BACK;
        if (!surface_refs[other] || r[2] != surface_objects + 4u * other) break;
        if (surface_locked[which] || surface_locked[other]) return 0x887601aeu;
        if (other == BACK && end_primitives()) return (u32)E_FAIL;
        port_vram_sync();
        if (!surface_pixels(other)) return (u32)E_FAIL;
        if (rendered == surface_address[which]) rendered = 0;
        u8 *dst = port_texture_window(surface_address[which], BUFFER_BYTES);
        if (!dst) return (u32)E_FAIL;
        memcpy(dst, (const void *)(uintptr_t)surface_address[other], BUFFER_BYTES);
        port_texture_written(surface_address[which], BUFFER_BYTES);
        return 0;
    }
    case 11: /* Flip, optional DDFLIP_WAIT */
        if (which == FRONT && !r[1] && !(r[2] & ~1u)) return flip_primary();
        break;
    case 12: { /* GetAttachedSurface */
        if (!r[1] || !r[2]) return (u32)E_INVALIDARG;
        u32 caps = *(const u32 *)ce_span(r[1], 4);
        u32 *result = ce_span(r[2], 4);
        *result = 0;
        if (which != FRONT || !(caps & 4u) || (caps & ~surface_caps(BACK))) return 0x887600ffu;
        *result = surface_objects + BACK * 4u;
        surface_refs[BACK]++;
        return 0;
    }
    case 14: { /* GetCaps */
        u32 caps[4] = {surface_caps(which)};
        memcpy(ce_span(r[1], sizeof caps), caps, sizeof caps);
        return 0;
    }
    case 21: { /* GetPixelFormat */
        static const u32 format[8] = {32, 0x40, 0, 16, 0xf800, 0x07e0, 0x001f, 0};
        u32 *out = ce_span(r[1], sizeof format);
        if (*out != sizeof format) return (u32)E_INVALIDARG;
        memcpy(out, format, sizeof format);
        return 0;
    }
    case 22: return describe_surface(which, r[1], 0);
    case 24: return 0; /* IsLost: the PVR mapping persists for the process. */
    case 25: /* Lock */
        if (!r[1] && !args->s[4]) return describe_surface(which, r[2], 1);
        break;
    case 32: /* Unlock */
        if (r[1] || !surface_locked[which]) return (u32)E_INVALIDARG;
        surface_locked[which] = 0;
        port_vram_sync();
        return 0;
    }
    port_log("Windows CE: unresolved surface %u method %u, args %08x %08x %08x\n",
             which, method, r[1], r[2], r[3]);
    port_exit("missing DirectDraw surface operation", PORT_EXIT_FAILED);
    return 0;
}
#endif
