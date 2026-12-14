/* Dreamcast Windows CE DirectInput 5. One controller on port A. Object
 * addresses and dispatch slots are offsets in the guest process. */
#ifndef DC_CE_INPUT_H
#define DC_CE_INPUT_H
#include "dc_addons.h"

static u32 input_method(u32 index, const PortTcArgs *args);
enum { INPUT_ROOT, INPUT_PAD, INPUT_COUNT, INPUT_SLOTS = 32 };
static u32 input_objects, input_refs[INPUT_COUNT];
static const GUID pad_id = {0xd3e98f88, 0xd84d, 0x11d0, {0x8c, 0x4a, 0, 0xc0, 0x4f, 0xb9, 0, 0x80}};
static const GUID device2w = {0x5944e683, 0xc92e, 0x11cf, {0xbf, 0xc7, 0x44, 0x45, 0x53, 0x54, 0, 0}};

static u32 input_create(const CeImport *imp, const PortTcArgs *args)
{
    const u32 *r = args->r;
    if (r[1] != 0x500 || !r[2] || r[3]) return unsupported(imp, args);
    if (!input_objects) input_objects = com_create(INPUT_COUNT, INPUT_SLOTS, input_method);
    if (!input_objects) return (u32)E_OUTOFMEMORY;
    input_refs[INPUT_ROOT]++;
    *(u32 *)ce_span(r[2], 4) = input_objects;
    port_log("Windows CE: DirectInputCreateW version %04x\n", r[1]);
    return 0;
}

static u32 input_enumerate(const PortTcArgs *args)
{
    const u32 *r = args->r;
    if (r[1] && r[1] != 4) return 0; /* joystick or all devices */
    u32 callback = r[2] | GUEST_RAM_BASE;
    if ((callback & 1u) || callback < PORT_IMAGE_BASE || callback >= imports[0].target)
        return (u32)E_INVALIDARG;
    struct Instance {
        u32 size;
        GUID instance, product;
        u32 type;
        wchar_t name[260], model[260];
        GUID force_feedback;
        u16 page, usage;
    };
    _Static_assert(sizeof(struct Instance) == 1100, "DIDEVICEINSTANCEW version 5");
    static const wchar_t model[] = L"Dreamcast Controller          ";
    static const wchar_t name[] = L"Produced By or Under License From SEGA ENTERPRISES,LTD.     ";
    u32 sp = port_tx_enter(0, 1104);
    struct Instance *pad = ce_span(sp, sizeof *pad);
    memset(pad, 0, sizeof *pad);
    pad->size = sizeof *pad;
    pad->instance = pad->product = pad_id;
    pad->type = 0x404; /* joystick, gamepad subtype */
    memcpy(pad->name, name, sizeof name);
    memcpy(pad->model, model, sizeof model);
    PortTcArgs cb = {0};
    cb.r[0] = sp;
    cb.r[1] = r[3];
    tc_call(callback, &cb);
    port_tx_leave(sp, 1104);
    return 0;
}

/* CE exposes the three functions on each expansion card separately.
 * The controller itself belongs to DirectInput. Use the same sockets
 * as the Dreamcast bus, including the no-card case. */
static u32 maple_enumerate(const PortTcArgs *args)
{
    const u32 *r = args->r;
    u32 callback = r[1] | GUEST_RAM_BASE;
    if (r[3] || (callback & 1u) || callback < PORT_IMAGE_BASE || callback >= imports[0].target)
        return (u32)E_INVALIDARG;
    struct Expansion {
        GUID id;
        u32 type, port, number, function, region, direction, current;
        wchar_t name[260], product[260];
    };
    static const u32 detail[] = {0x000f4100, 0x00051000, 0x7e7e3f40};
    static const wchar_t product[] = L"Visual Memory";
    u32 sockets = maple_card_sockets() & 3u;
    for (u32 socket = 0; socket < 2; socket++) {
        if (!(sockets & (1u << socket))) continue;
        for (u32 f = 0; f < _countof(detail); f++) {
            u32 type = 2u << f;
            if (r[0] && !(r[0] & type)) continue;
            u32 bytes = (sizeof(struct Expansion) + 7u) & ~7u;
            u32 sp = port_tx_enter(0, bytes);
            struct Expansion *dev = ce_span(sp, bytes);
            memset(dev, 0, bytes);
            dev->id.Data1 = dev->type = type;
            dev->id.Data2 = 0xd84d;
            dev->id.Data3 = 0x11d0;
            memcpy(dev->id.Data4, &detail[f], 4);
            dev->id.Data4[4] = (u8)((f << 5) | (4u >> socket));
            dev->id.Data4[5] = 1;
            dev->number = socket + 1;
            dev->function = f;
            dev->region = 0x0f;
            memcpy(dev->product, product, sizeof product);
            PortTcArgs cb = {0};
            cb.r[0] = sp;
            cb.r[1] = r[2];
            u32 more = tc_call(callback, &cb);
            port_tx_leave(sp, bytes);
            if (!more) return 0;
        }
    }
    return 0;
}

/* The SDK enumerates only the controls present. Button instances are
 * consecutive, their usage values identify each physical control. */
static const struct { u32 usage, mask; } pad_buttons[] = {
    {0, HOST_PAD_A}, {1, HOST_PAD_B}, {3, HOST_PAD_START},
    {4, HOST_PAD_LEFT}, {5, HOST_PAD_RIGHT}, {6, HOST_PAD_DOWN}, {7, HOST_PAD_UP},
    {8, HOST_PAD_X}, {9, HOST_PAD_Y}, {16, 0}, {17, 0}
};
static int pad_format, pad_acquired;

static u32 enum_controls(const u32 *r)
{
    struct Control {
        u32 size;
        GUID id;
        u32 offset, type, flags;
        wchar_t name[260];
        u32 force, resolution;
        u16 collection, designator, page, usage;
        u32 dimension;
        u16 exponent, reserved;
    };
    _Static_assert(sizeof(struct Control) == 576, "DIDEVICEOBJECTINSTANCEW");
    u32 callback = r[1] | GUEST_RAM_BASE;
    if ((callback & 1u) || callback < PORT_IMAGE_BASE || callback >= imports[0].target)
        return (u32)E_INVALIDARG;
    for (u32 i = 0; i < 2 + _countof(pad_buttons); i++) {
        u32 kind = i < 2 ? 2u : 4u, instance = i < 2 ? i : i - 2u;
        if (r[3] && !(r[3] & kind)) continue;
        u32 sp = port_tx_enter(0, sizeof(struct Control));
        struct Control *desc = ce_span(sp, sizeof *desc);
        memset(desc, 0, sizeof *desc);
        desc->size = sizeof *desc;
        GUID id = {0xa36d02e0, 0xc9f3, 0x11cf, {0xbf, 0xc7, 0x44, 0x45, 0x53, 0x54, 0, 0}};
        id.Data1 += i < 2 ? i : 16u;
        desc->id = id;
        desc->type = kind | (instance << 8);
        desc->offset = i < 2 ? 4u * i : 48u + instance;
        desc->page = i < 2 ? 1 : 9;
        desc->usage = (u16)(i < 2 ? 0x30u + i : 0xff00u + pad_buttons[instance].usage);
        PortTcArgs cb = {0};
        cb.r[0] = sp;
        cb.r[1] = r[2];
        u32 more = tc_call(callback, &cb);
        port_tx_leave(sp, sizeof(struct Control));
        if (!more) break;
    }
    return 0;
}

static u32 joystick_state(u32 address)
{
    /* DIJOYSTATE with the Dragon SDK's button usages (FF00..FF11).
     * The two triggers are analogue buttons. Unused POVs are centred. */
    struct Joystick {
        s32 axes[8];
        u32 pov[4];
        u8 buttons[32];
    };
    _Static_assert(sizeof(struct Joystick) == 80, "DIJOYSTATE");
    HostPad pads[HOST_PADS] = {0};
    dc_pads_read(pads);
    struct Joystick *state = ce_span(address, sizeof *state);
    memset(state, 0, sizeof *state);
    memset(state->pov, 0xff, sizeof state->pov);
    state->axes[0] = pads[0].x + 128;
    state->axes[1] = pads[0].y + 128;
    for (u32 i = 0; i < _countof(pad_buttons); i++) {
        u32 usage = pad_buttons[i].usage;
        state->buttons[i] = usage == 16 ? pads[0].r : usage == 17 ? pads[0].l :
                             (pads[0].buttons & pad_buttons[i].mask) ? 0x80 : 0;
    }
    return 0;
}

static u32 input_method(u32 index, const PortTcArgs *args)
{
    const u32 *r = args->r;
    u32 which = index / INPUT_SLOTS, method = index % INPUT_SLOTS;
    if (r[0] != input_objects + which * 4u || !input_refs[which]) {
        port_exit("invalid DirectInput interface", PORT_EXIT_FAILED);
        return 0;
    }
    if (!method) {
        u32 *out = ce_span(r[2], 4);
        const GUID *iid = ce_span(r[1], sizeof *iid);
        *out = 0;
        if (memcmp(iid, &ce_unknown, sizeof *iid) &&
            (which != INPUT_PAD || memcmp(iid, &device2w, sizeof *iid))) return (u32)E_NOINTERFACE;
        input_refs[which]++;
        *out = r[0];
        return 0;
    }
    if (method == 1) return ++input_refs[which];
    if (method == 2) {
        if (which == INPUT_PAD && input_refs[which] == 1) pad_format = pad_acquired = 0;
        return --input_refs[which];
    }
    if (which == INPUT_PAD) switch (method) {
    case 3: { /* GetCapabilities */
        u32 caps[11] = {44, 1, 0x404, 2, _countof(pad_buttons)};
        u32 *dst = ce_span(r[1], sizeof caps);
        if (*dst != sizeof caps) return (u32)E_INVALIDARG;
        memcpy(dst, caps, sizeof caps);
        return 0;
    }
    case 4: return enum_controls(r);
    case 7: /* Acquire needs a data format. */
        if (!pad_format) return (u32)E_INVALIDARG;
        if (pad_acquired) return 1;
        pad_acquired = 1;
        return 0;
    case 8: pad_acquired = 0; return 0;
    case 9:
        if (!pad_acquired) return 0x8007000cu; /* DIERR_NOTACQUIRED */
        if (r[1] == 80 && r[2]) return joystick_state(r[2]);
        break;
    case 11: { /* SetDataFormat */
        const u32 *fmt = ce_span(r[1], 24);
        if (fmt[0] != 24 || fmt[1] != 16 || fmt[3] != 80) break;
        pad_format = 1;
        return 0;
    }
    case 13: /* SetCooperativeLevel */
        if (r[1] == CE_WINDOW && (r[2] == 5 || r[2] == 6)) return 0;
        break;
    }
    if (which == INPUT_ROOT && method == 4) return input_enumerate(args);
    if (which == INPUT_ROOT && method == 3) { /* CreateDevice */
        if (r[3] || memcmp(ce_span(r[1], sizeof pad_id), &pad_id, sizeof pad_id)) return (u32)E_INVALIDARG;
        *(u32 *)ce_span(r[2], 4) = input_objects + INPUT_PAD * 4u;
        input_refs[INPUT_PAD]++;
        return 0;
    }
    if (which == INPUT_PAD && method == 5 && (r[1] == 20 || r[1] == 22)) {
        u32 *prop = ce_span(r[2], 20);
        if (prop[0] != 20 || prop[1] != 16 || prop[2] || prop[3]) return (u32)E_INVALIDARG;
        prop[4] = 0; /* port A, expansion slot at the top */
        return 0;
    }
    port_log("Windows CE: unresolved DirectInput %u method %u, args %08x %08x %08x\n",
             which, method, r[1], r[2], r[3]);
    port_exit("missing Windows CE input service", PORT_EXIT_FAILED);
    return 0;
}
#endif
