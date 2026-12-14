/* CE DirectDraw interfaces. Vtables live in guest RAM. Their slot addresses
 * are dispatch tokens, never host pointers. Interfaces share one IUnknown. */
#ifndef DC_CE_DRAW_H
#define DC_CE_DRAW_H
#include "com.h"
#include "surfaces.h"
#include "textures.h"

enum { DRAW, DRAW4, D3D3, INTERFACES, METHODS = 32 };
static const GUID ce_iids[INTERFACES] = {
    {0x6c14db80, 0xa733, 0x11ce, {0xa5, 0x21, 0x00, 0x20, 0xaf, 0x0b, 0xe5, 0x60}},
    {0x9c59509a, 0x39bd, 0x11d1, {0x8c, 0x4a, 0x00, 0xc0, 0x4f, 0xd9, 0x30, 0xc5}},
    {0xbb223240, 0xe72b, 0x11d0, {0xa9, 0xb4, 0x00, 0xaa, 0x00, 0xc0, 0x99, 0x3e}}
};
static const char *const interfaces[] = {"IDirectDraw", "IDirectDraw4", "IDirect3D3"};
static u32 draw_object, references, cooperative_flags;
static u32 draw_method(u32 index, const PortTcArgs *args);
static const GUID hal = {0x84e63de0, 0x46aa, 0x11cf, {0x81, 0x6f, 0, 0, 0xc0, 0x20, 0x15, 0x6e}};

static u32 create_draw(const CeImport *imp, const PortTcArgs *args)
{
    const u32 *r = args->r;
    if (references || r[0] || !r[1] || r[2]) return unsupported(imp, args);
    if (!draw_object) draw_object = com_create(INTERFACES, METHODS, draw_method);
    if (!draw_object) return (u32)E_OUTOFMEMORY;
    *(u32 *)ce_span(r[1], 4) = draw_object;
    references = 1;
    cooperative_flags = 0;
    port_log("Windows CE: DirectDrawCreate primary display\n");
    return 0;
}

/* DX6 D3DDEVICEDESC, 252 bytes. The Dragon HAL reports 4 for the nested
 * size fields even though the software descriptor uses the struct sizes.
 * Observed together in FlycastRedux CE process RAM after EnumDevices. */
typedef struct {
    u32 size, flags, color, caps, transform[2], clip, lighting[4];
    u32 lines[14], triangles[14], render_depth, z_depth, buffer, vertices;
    u32 texture[4], stipple[4], repeat, aspect, anisotropy;
    float guard[4], adjust;
    u32 stencil, fvf, operations;
    u16 stages, textures;
} CeD3DCaps;
_Static_assert(sizeof(CeD3DCaps) == 252, "DX6 descriptor layout");

static void device_caps(CeD3DCaps *hardware, CeD3DCaps *sw)
{
    static const u32 primitive[] = {
        4, 0x72, 0x281a1, 0xff, 0x1bf3, 0x18ff, 0x40, 0xc528a, 0x8f, 0x701073f, 0xcf, 7, 0, 0
    };
    CeD3DCaps hw = {
        sizeof(CeD3DCaps), 0x7ff, 2, 0xe41, {4, 1}, 1, {4, 15, 1, 16},
        {0}, {0}, 0x700, 0x400, 0, 32767, {8, 8, 1024, 1024}, {8, 8, 4, 4},
        256, 128, 16, {-1024, -1024, 1024, 1024}, 0, 0, 4, 0x5f, 8, 8
    };
    memcpy(hw.lines, primitive, sizeof primitive);
    memcpy(hw.triangles, primitive, sizeof primitive);
    *hardware = hw;
    memset(sw, 0, sizeof *sw);
    sw->size = sizeof *sw;
    sw->caps = sw->clip = sw->transform[1] = sw->lighting[2] = 1;
    sw->transform[0] = sizeof sw->transform;
    sw->lighting[0] = sizeof sw->lighting;
    sw->lighting[1] = 15;
    sw->lines[0] = sw->triangles[0] = sizeof sw->lines;
    sw->vertices = 32767;
}

#include "device3.h"

static u32 enum_devices(u32 callback, u32 context)
{
    static const wchar_t desc[] = L"Microsoft Direct3D Hardware acceleration through Direct3D HAL";
    static const wchar_t name[] = L"Direct3D HAL";
    struct Enumeration {
        GUID id;
        wchar_t description[_countof(desc)], driver[_countof(name)];
        CeD3DCaps hw, sw;
    };
    u32 target = callback | GUEST_RAM_BASE;
    if ((target & 1u) || target < PORT_IMAGE_BASE || target >= imports[0].target)
        return (u32)E_INVALIDARG;
    u32 size = (sizeof(struct Enumeration) + 7u) & ~7u;
    u32 sp = port_tx_enter(0, size);
    struct Enumeration *data = ce_span(sp, size);
    memset(data, 0, size);
    data->id = hal;
    memcpy(data->description, desc, sizeof desc);
    memcpy(data->driver, name, sizeof name);
    device_caps(&data->hw, &data->sw);
    PortTcArgs cb = {0};
    cb.r[0] = sp;
    cb.r[1] = sp + offsetof(struct Enumeration, description);
    cb.r[2] = sp + offsetof(struct Enumeration, driver);
    cb.r[3] = sp + offsetof(struct Enumeration, hw);
    cb.s[4] = sp + offsetof(struct Enumeration, sw);
    cb.s[5] = context;
    port_log("Windows CE: Direct3D HAL enumeration callback %08x\n", target);
    tc_call(target, &cb);
    port_tx_leave(sp, size);
    return 0;
}

static u32 draw_caps(u32 driver, u32 software)
{
    /* DDCAPS_DX6 from the CE display driver at startup. The software
     * descriptor exposes the same blits but has no free video memory. */
    u32 caps[95] = {sizeof caps, 0x154b87c1, 0x209002, 0x200, 0x15480};
    if ((!driver && !software) || (driver && *(u32 *)ce_span(driver, 4) != sizeof caps) ||
        (software && *(u32 *)ce_span(software, 4) != sizeof caps)) return (u32)E_INVALIDARG;
    caps[14] = 0x400; /* 16-bit depth */
    caps[15] = 8u << 20;
    caps[16] = 0x493a00;
    caps[17] = 0x1d47f3c;
    caps[19] = 3;
    caps[25] = 1;
    caps[31] = 0x1000;
    caps[32] = 0x80010000;
    caps[33] = caps[91] = 0x443fb7c;
    if (driver) memcpy(ce_span(driver, sizeof caps), caps, sizeof caps);
    caps[16] = 0;
    if (software) memcpy(ce_span(software, sizeof caps), caps, sizeof caps);
    return 0;
}

static u32 draw_modes(const PortTcArgs *args)
{
    const u32 *r = args->r;
    u32 target = args->s[4] | GUEST_RAM_BASE;
    if (r[1] || r[2] || (target & 1u) || target < PORT_IMAGE_BASE || target >= imports[0].target)
        return (u32)E_INVALIDARG;
    /* DDSURFACEDESC2 for the VGA RGB565 scan-out. */
    u32 mode[31] = {sizeof mode, 0x4100e, 480, 640, 1280, 0, 60};
    mode[18] = 32;
    mode[19] = 0x40;
    mode[21] = 16;
    mode[22] = 0xf800;
    mode[23] = 0x07e0;
    mode[24] = 0x001f;
    PortTcArgs cb = {0};
    u32 sp = port_tx_enter(0, 128);
    memcpy(ce_span(sp, sizeof mode), mode, sizeof mode);
    cb.r[0] = sp;
    cb.r[1] = r[3];
    port_log("Windows CE: enumerating 640x480 RGB565, callback %08x\n", target);
    tc_call(target, &cb);
    port_tx_leave(sp, 128);
    return 0;
}

static u32 draw_method(u32 index, const PortTcArgs *args)
{
    const u32 *r = args->r;
    u32 which = index / METHODS, method = index % METHODS;
    if (!references || r[0] != draw_object + which * 4u) {
        port_exit("invalid DirectDraw interface", PORT_EXIT_FAILED);
        return 0;
    }
    switch (method) {
    case 0: { /* QueryInterface */
        const void *iid = ce_span(r[1], sizeof(GUID));
        u32 *result = ce_span(r[2], 4);
        *result = 0;
        for (u32 i = 0; i < INTERFACES; i++) {
            if (!memcmp(iid, ce_iids + i, sizeof(GUID)) || (i == DRAW && !memcmp(iid, &ce_unknown, sizeof(GUID)))) {
                *result = draw_object + i * 4u;
                references++;
                port_log("Windows CE: QueryInterface %s\n", interfaces[i]);
                return 0;
            }
        }
        return (u32)E_NOINTERFACE;
    }
    case 1: return ++references;
    case 2: return --references;
    case 19: /* RestoreDisplayMode */
        if (which != DRAW4 || !cooperative_flags) break;
        client_width = 640;
        client_height = 480;
        return 0;
    case 20: /* SetCooperativeLevel */
        if (which == D3D3) break;
        if (!created || r[1] != CE_WINDOW || r[2] != 0x11u) return (u32)E_INVALIDARG;
        cooperative_flags = r[2]; /* DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN */
        return 0;
    case 21: /* SetDisplayMode */
        if (which != DRAW4) break;
        if (!cooperative_flags || r[1] != 640 || r[2] != 480 || r[3] != 16 ||
            (args->s[4] && args->s[4] != 60) || args->s[5]) break;
        client_width = r[1];
        client_height = r[2];
        port_log("Windows CE: selected 640x480 RGB565 VGA\n");
        return 0;
    }
    if (which == D3D3 && method == 3) return enum_devices(r[1], r[2]);
    if (which == D3D3 && method == 5) return create_material(r[1], r[2]);
    if (which == D3D3 && method == 6) return create_viewport(r[1], r[2]);
    if (which == D3D3 && method == 8) return create_device3(args);
    /* FlipToGDISurface has no work before the first Flip. The initial
     * primary at VRAM offset zero already is the GDI surface. */
    if (which == DRAW4 && method == 10 && surface_refs[FRONT] &&
        surface_address[FRONT] == 0xa4000000u && !surface_locked[FRONT]) return 0;
    if (which == DRAW4 && method == 11) return draw_caps(r[1], r[2]);
    if (which == DRAW4 && method == 12) { /* GetDisplayMode */
        u32 status = describe_surface(FRONT, r[1], 0);
        if (status) return status;
        u32 *desc = ce_span(r[1], 124);
        desc[1] = 0x4100e;
        desc[5] = desc[26] = 0;
        desc[6] = 60;
        return 0;
    }
    if (which == DRAW4 && method == 8) return draw_modes(args);
    if (which == DRAW4 && method == 6 && r[1] && *(u32 *)ce_span(r[1], 4) == 124) {
        const u32 *desc = ce_span(r[1], 124);
        port_log("Windows CE: CreateSurface flags %08x, caps %08x, %ux%u, %u back buffers\n",
                 desc[1], desc[26], desc[3], desc[2], desc[5]);
        if (desc[1] == 0x21 && desc[26] == 0x2218 && desc[5] == 1 && !r[3])
            return create_primary(r[2]);
        if (desc[1] == 0x1007 && (desc[26] == 0x5000 || desc[26] == 0x1000) && !r[3])
            return create_texture(desc, r[2]);
    }
    port_log("Windows CE: unresolved %s method %u, args %08x %08x %08x\n",
             interfaces[which], method, r[1], r[2], r[3]);
    port_exit("missing Windows CE graphics service", PORT_EXIT_FAILED);
    return 0;
}
#endif
