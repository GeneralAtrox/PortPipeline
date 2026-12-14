/* One CE viewport on the VGA back buffer. Keep the full clip volume,
 * including the depth range, in the format set by the application. */
#ifndef DC_CE_VIEWPORT_H
#define DC_CE_VIEWPORT_H

static u32 viewport_method(u32 index, const PortTcArgs *args);
enum { VIEWPORT_SLOTS = 21 };
static u32 viewport, viewport_refs, viewport_format, viewport_desc[11];
static u32 viewport_background;
static int viewport_attached, viewport_current;

static void detach_viewport(void)
{
    viewport_attached = viewport_current = 0;
    viewport_refs--;
}

static u32 create_viewport(u32 result, u32 outer)
{
    if (!result || outer || viewport_refs) return (u32)E_INVALIDARG;
    if (!viewport) viewport = com_create(1, VIEWPORT_SLOTS, viewport_method);
    if (!viewport) return (u32)E_OUTOFMEMORY;
    viewport_format = 0;
    viewport_background = 0;
    viewport_refs = 1;
    *(u32 *)ce_span(result, 4) = viewport;
    return 0;
}

static u32 viewport_method(u32 method, const PortTcArgs *args)
{
    static const GUID iid = {0xb0ab3b61, 0x33d7, 0x11d1, {0xa9, 0x81, 0, 0xc0, 0x4f, 0xd7, 0xb1, 0x74}};
    const u32 *r = args->r;
    if (!viewport_refs || r[0] != viewport) {
        port_exit("invalid Direct3D viewport", PORT_EXIT_FAILED);
        return 0;
    }
    if (method == 0) return com_query(r, &iid, &viewport_refs);
    if (method == 1) return ++viewport_refs;
    if (method == 2) return --viewport_refs;
    int clear = method == 20 && !r[1] && !r[2] && r[3] == 1;
    u32 c = args->s[4];
    if (method == 12 && r[1] == 1 && r[2] && r[3] && !(r[3] & ~3u) && viewport_current) {
        const u32 *rect = ce_span(r[2], 16);
        if (!rect[0] && !rect[1] && rect[2] == 640 && rect[3] == 480) {
            /* PVR starts the scene with a freshly cleared depth buffer. */
            if (!(r[3] & 1u)) return 0;
            clear = 1;
            c = 0;
            if (valid_material(viewport_background)) {
                f32 rgb[3];
                memcpy(rgb, materials[(viewport_background - material_base) / 4u].desc + 1, sizeof rgb);
                for (int i = 0; i < 3; i++) {
                    f32 v = rgb[i];
                    c = (c << 8) | (v >= 1 ? 255u : v > 0 ? (u32)(v * 255 + 0.5f) : 0);
                }
            }
        }
    }
    if (clear && viewport_current && viewport_format) {
        /* Clear2 without rectangles covers the current viewport. D3DCOLOR
         * uses AARRGGBB, while the selected back buffer is RGB565. */
        if (surface_locked[BACK]) return 0x887601aeu;
        clear_color = c | 0xff000000u;
        if (rendered == surface_address[BACK]) rendered = 0;
        u16 color = (u16)(((c >> 8) & 0xf800u) | ((c >> 5) & 0x7e0u) | ((c >> 3) & 31u));
        u16 *pixels = (u16 *)port_texture_window(surface_address[BACK], BUFFER_BYTES);
        if (!pixels) return (u32)E_FAIL;
        for (u32 y = 0; y < viewport_desc[4]; y++) {
            u16 *row = pixels + (viewport_desc[2] + y) * 640 + viewport_desc[1];
            for (u32 x = 0; x < viewport_desc[3]; x++) row[x] = color;
        }
        port_texture_written(surface_address[BACK], BUFFER_BYTES);
        return 0;
    }
    if (method == 8) { /* SetBackground */
        if (r[1] && !valid_material(r[1])) return (u32)E_INVALIDARG;
        viewport_background = r[1];
        return 0;
    }
    if (method == 9) { /* GetBackground */
        *(u32 *)ce_span(r[1], 4) = viewport_background;
        *(u32 *)ce_span(r[2], 4) = valid_material(viewport_background);
        return 0;
    }
    if (method == 4 || method == 5 || method == 16 || method == 17) {
        u32 *desc = ce_span(r[1], sizeof viewport_desc);
        if (desc[0] != sizeof viewport_desc) return (u32)E_INVALIDARG;
        if (method & 1u) { /* SetViewport, SetViewport2 */
            if (!desc[3] || !desc[4] || desc[3] > 640 || desc[4] > 480 ||
                desc[1] > 640 - desc[3] || desc[2] > 480 - desc[4]) return (u32)E_INVALIDARG;
            viewport_format = method;
            memcpy(viewport_desc, desc, sizeof viewport_desc);
            return 0;
        }
        if (viewport_format == method + 1) {
            memcpy(desc, viewport_desc, sizeof viewport_desc);
            return 0;
        }
    }
    port_log("Windows CE: unresolved IDirect3DViewport3 method %u, args %08x %08x %08x\n",
             method, r[1], r[2], r[3]);
    port_exit("missing Direct3D viewport operation", PORT_EXIT_FAILED);
    return 0;
}
#endif
