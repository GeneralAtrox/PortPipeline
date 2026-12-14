/* The CE HAL exposes a Direct3D device bound to the flip chain. Own the
 * render target and the parent until the last device reference is gone.
 * Unimplemented scene and drawing calls must stop the startup probe. */
#ifndef DC_CE_DEVICE3_H
#define DC_CE_DEVICE3_H
static u32 device3, device3_refs;
#include "material.h"
#include "viewport.h"

static u32 device3_method(u32 method, const PortTcArgs *args);
enum { DEVICE3_SLOTS = 42 };
static u32 bound_texture[8];
static int in_scene;
typedef struct { u32 value; int set; } CeState;
static CeState render_state[145], stage_state[8][24], light_state[9];
static f32 transform[7][16]; /* WORLD, VIEW, PROJECTION, WORLD1..3 */

#include "primitives.h"

static u32 bind_texture(u32 stage, u32 object)
{
    if (stage >= _countof(bound_texture)) return (u32)E_INVALIDARG;
    if (object) {
        u32 offset = object - texture_base;
        if (!texture_base || (offset & 7u) != 4u || offset / 8u >= TEX_COUNT ||
            !textures[offset / 8u].refs) return (u32)E_INVALIDARG;
        textures[offset / 8u].refs++;
    }
    u32 old = bound_texture[stage];
    if (old) textures[(old - texture_base) / 8u].refs--;
    bound_texture[stage] = object;
    return 0;
}

static u32 device_state(CeState *states, u32 count, u32 index, u32 data, int write)
{
    if (index >= count) return (u32)E_INVALIDARG;
    if (write) {
        states[index].value = data;
        states[index].set = 1;
    } else if (states[index].set) {
        *(u32 *)ce_span(data, 4) = states[index].value;
    } else {
        port_log("Windows CE: read of unimplemented Direct3D default %u\n", index);
        port_exit("missing Direct3D default state", PORT_EXIT_FAILED);
    }
    return 0;
}

static u32 create_device3(const PortTcArgs *args)
{
    const u32 *r = args->r;
    if (!r[1] || !r[3] || args->s[4]) return (u32)E_INVALIDARG;
    u32 *result = ce_span(r[3], 4);
    *result = 0;
    if (memcmp(ce_span(r[1], sizeof hal), &hal, sizeof hal) ||
        device3_refs || !surface_refs[BACK] || r[2] != surface_objects + BACK * 4u) {
        port_exit("unsupported Direct3D device or render target", PORT_EXIT_FAILED);
        return 0;
    }
    if (!device3) device3 = com_create(1, DEVICE3_SLOTS, device3_method);
    if (!device3) return (u32)E_OUTOFMEMORY;
    references++;
    surface_refs[BACK]++;
    in_scene = 0;
    memset(render_state, 0, sizeof render_state);
    memset(stage_state, 0, sizeof stage_state);
    memset(light_state, 0, sizeof light_state);
    memset(transform, 0, sizeof transform);
    for (u32 i = 1; i < _countof(transform); i++)
        for (u32 j = 0; j < 16; j += 5) transform[i][j] = 1.0f;
    device3_refs = 1;
    *result = device3;
    port_log("Windows CE: IDirect3DDevice3 bound to RGB565 back buffer\n");
    return 0;
}

static u32 enum_texture_formats(u32 callback, u32 context)
{
    /* CE's nine DDPIXELFORMAT entries in driver order, including the
     * palette formats (FlycastRedux CE RAM, D3D format table). */
    static const u32 formats[][8] = {
        {32, 0x40, 0, 16, 0x7c00, 0x03e0, 0x1f, 0},
        {32, 0x41, 0, 16, 0x7c00, 0x03e0, 0x1f, 0x8000},
        {32, 0x40, 0, 16, 0xf800, 0x07e0, 0x1f, 0},
        {32, 0x41, 0, 16, 0x0f00, 0x00f0, 0x0f, 0xf000},
        {32, 0x41, 0, 32, 0xff0000, 0xff00, 0xff, 0xff000000},
        {32, 0x40, 0, 32, 0xff0000, 0xff00, 0xff, 0},
        {32, 0x40, 0, 8, 0xe0, 0x1c, 3, 0},
        {32, 0x48, 0, 4, 0, 0, 0, 0},
        {32, 0x60, 0, 8, 0, 0, 0, 0}
    };
    u32 target = callback | GUEST_RAM_BASE;
    if ((target & 1u) || target < PORT_IMAGE_BASE || target >= imports[0].target)
        return (u32)E_INVALIDARG;
    for (u32 i = 0; i < _countof(formats); i++) {
        PortTcArgs cb = {0};
        u32 sp = port_tx_enter(0, sizeof formats[i]);
        memcpy(ce_span(sp, sizeof formats[i]), formats[i], sizeof formats[i]);
        cb.r[0] = sp;
        cb.r[1] = context;
        u32 more = tc_call(target, &cb);
        port_tx_leave(sp, sizeof formats[i]);
        if (!more) break;
    }
    return 0;
}

static u32 device3_method(u32 method, const PortTcArgs *args)
{
    static const GUID iid = {0xb0ab3b60, 0x33d7, 0x11d1, {0xa9, 0x81, 0, 0xc0, 0x4f, 0xd7, 0xb1, 0x74}};
    const u32 *r = args->r;
    if (!device3_refs || r[0] != device3) {
        port_exit("invalid Direct3D device", PORT_EXIT_FAILED);
        return 0;
    }
    switch (method) {
    case 0: return com_query(r, &iid, &device3_refs);
    case 1: return ++device3_refs;
    case 2:
        if (!--device3_refs) {
            if (viewport_attached) detach_viewport();
            for (u32 i = 0; i < _countof(bound_texture); i++) bind_texture(i, 0);
            for (u32 i = 0; i < MATERIAL_COUNT; i++) materials[i].handle = 0;
            surface_refs[BACK]--;
            references--;
        }
        return device3_refs;
    case 3: { /* GetCaps */
        CeD3DCaps hw, sw;
        if ((!r[1] && !r[2]) || (r[1] && *(u32 *)ce_span(r[1], 4) != sizeof hw) ||
            (r[2] && *(u32 *)ce_span(r[2], 4) != sizeof sw)) return (u32)E_INVALIDARG;
        device_caps(&hw, &sw);
        if (r[1]) memcpy(ce_span(r[1], sizeof hw), &hw, sizeof hw);
        if (r[2]) memcpy(ce_span(r[2], sizeof sw), &sw, sizeof sw);
        return 0;
    }
    case 5: /* AddViewport */
        if (!viewport_refs || r[1] != viewport || viewport_attached) return (u32)E_INVALIDARG;
        viewport_refs++;
        viewport_attached = 1;
        return 0;
    case 6: /* DeleteViewport */
        if (!viewport_attached || r[1] != viewport) return (u32)E_INVALIDARG;
        detach_viewport();
        return 0;
    case 8: return enum_texture_formats(r[1], r[2]);
    case 9: /* BeginScene */
        if (in_scene) return 0x887602f8u;
        in_scene = 1;
        return 0;
    case 10: /* EndScene */
        if (!in_scene) return 0x887602f9u;
        in_scene = 0;
        return 0;
    case 11: /* GetDirect3D */
        *(u32 *)ce_span(r[1], 4) = draw_object + D3D3 * 4u;
        references++;
        return 0;
    case 12: /* SetCurrentViewport */
        if (!viewport_attached || r[1] != viewport) return (u32)E_INVALIDARG;
        viewport_current = 1;
        return 0;
    case 13: /* GetCurrentViewport */
        if (!viewport_current) return (u32)E_FAIL;
        *(u32 *)ce_span(r[1], 4) = viewport;
        viewport_refs++;
        return 0;
    case 15: /* GetRenderTarget */
        *(u32 *)ce_span(r[1], 4) = surface_objects + BACK * 4u;
        surface_refs[BACK]++;
        return 0;
    case 21: case 22: /* Get/SetRenderState */
        return device_state(render_state, _countof(render_state), r[1], r[2], method == 22);
    case 23: case 24: /* Get/SetLightState */
        return device_state(light_state, _countof(light_state), r[1], r[2], method == 24);
    case 25: case 26: { /* Set/GetTransform. TL vertices bypass the transform stage. */
        if (!r[1] || r[1] >= _countof(transform) || !r[2]) return (u32)E_INVALIDARG;
        void *data = ce_span(r[2], sizeof transform[0]);
        if (method == 25) memcpy(transform[r[1]], data, sizeof transform[0]);
        else memcpy(data, transform[r[1]], sizeof transform[0]);
        return 0;
    }
    case 28: case 29: /* DrawPrimitive, DrawIndexedPrimitive */
        return draw_primitives(args, method == 29);
    case 37: /* GetTexture */
        if (r[1] >= _countof(bound_texture) || !r[2]) return (u32)E_INVALIDARG;
        *(u32 *)ce_span(r[2], 4) = bound_texture[r[1]];
        if (bound_texture[r[1]]) textures[(bound_texture[r[1]] - texture_base) / 8u].refs++;
        return 0;
    case 38: return bind_texture(r[1], r[2]);
    case 39: case 40: /* Get/SetTextureStageState */
        if (r[1] >= _countof(stage_state)) return (u32)E_INVALIDARG;
        return device_state(stage_state[r[1]], _countof(stage_state[0]), r[2], r[3], method == 40);
    }
    port_log("Windows CE: unresolved IDirect3DDevice3 method %u, args %08x %08x %08x\n",
             method, r[1], r[2], r[3]);
    port_exit("missing Direct3D device operation", PORT_EXIT_FAILED);
    return 0;
}
#endif
