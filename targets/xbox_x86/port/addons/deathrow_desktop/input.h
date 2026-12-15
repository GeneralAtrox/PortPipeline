/* The keyboard object at 565b78 is shared by profile and controller names.
 * Deliver the selected cell to its retail event handler so the game still
 * enforces its own alphabet, first-key replacement, length and validation. */
#define DR_KEYS 0x565b78u
static int dr_typing(void)
{
    return rd32(DR_KEYS + 0x20) == 1 && !rd32(DR_KEYS) && rd32(DR_KEYS + 0x40) == 65;
}

static void dr_key(XbCpu *cpu, int code)
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 ";
    const char *cell = code > 0 && code < 128 ? strchr(alphabet, code) : NULL;
    u32 action;
    if (cell) {
        wr32(DR_KEYS + 0x24, (u32)(cell - alphabet));
        action = 4;
    } else if (code == '\b') action = 5;
    else if (code == '\n' || code == '\r') action = 10;
    else if (code == 27) action = 11;
    else return;
    XbCpu call = *cpu;
    call.esp -= 16;
    if (!xbp_ram(call.esp, 16)) return;
    call.ecx = DR_KEYS;
    call.eax = call.esp;
    wr32(call.eax, action);
    wr32(call.eax + 12, 1);
    xbp_guest_call(&call, 0x80ba0, 0, NULL);
}

static int dr_cell(float x, float y)
{
    if (x < 106 || x >= 522 || y < 177 || y >= 337) return -1;
    return (int)((x - 106) / 32) + 13 * (int)((y - 177) / 32);
}

static s8 dr_motion(float v)
{
    return v < -127 ? -127 : v > 127 ? 127 : (s8)v;
}

static u32 dr_state_ptr(void)
{
    u32 match = rd32(DR_MATCH);
    if (!match || !xbp_ram(match, 0x3c)) return 0;
    u32 state = rd32(match + 0x38);
    return state && xbp_ram(state, 0xfc) ? state : 0;
}

static u32 dr_match_state(void)
{
    u32 state = dr_state_ptr();
    return state ? rd32(state + 0xb8) : 0;
}

/* B17FA reconciles a human's look with their body after stick decoding.
 * Right X is strafe, so leave both physical sticks alone. Use the legacy
 * 0.15 degrees per pixel and clamp pitch to the orbit camera limits. */
static void dr_turn(XbCpu *cpu, u32 address, void *ctx)
{
    (void)address;
    (void)ctx;
    if (rd32(cpu->esp) != 0xb17ff || dr_match_state() != 8) return;
    u32 human = rd32(cpu->esp + 4);
    if (!xbp_ram(human, 0x50) || rd32(human) != 0x25654c) return;
    u32 seat = rd32(human + 0x4c), actor = rd32(human + 8);
    if (seat >= 4 || !xbp_ram(actor, 0xe00) || rd32(actor + 0xdf0) != human ||
        rd32(actor + 0xdfc) != human) return;
    float delta[2] = {0};
    if (xbp_net_active()) {
        s8 motion[2];
        xbp_net_motion(seat, motion);
        delta[0] = motion[0];
        delta[1] = motion[1];
    } else {
        if (seat) return;
        /* A virtual controller can briefly borrow port zero. */
        u32 slot = dr.live ? dr_slot(actor) : DR_NONE;
        if (slot != DR_NONE && dr.roster.seats[slot] != 0) return;
        delta[0] = desktop.dx;
        delta[1] = desktop.dy;
        desktop.dx = desktop.dy = 0;
        xbp_state_event(delta, sizeof delta);
    }
    if (!delta[0] && !delta[1]) return;
    const float sensitivity = 0.00261799388f;
    float yaw = remainderf(dr_float(actor + 0xcfc) + delta[0] * sensitivity, 6.28318531f);
    float pitch = dr_float(actor + 0xcf8) - delta[1] * sensitivity;
    pitch = fmaxf(-0.95993109f, fminf(1.55334303f, pitch));
    memcpy(xbp_ram(actor + 0xcfc, 4), &yaw, sizeof yaw);
    memcpy(xbp_ram(actor + 0xcf8, 4), &pitch, sizeof pitch);
    /* FAB20 chooses the camera per controller. In court modes B3FB0
     * targets along body heading rather than the orbit camera's yaw. */
    u32 camera = rd32((rd8(0x5658cc) == 1 ? 0x5634fcu : 0x5634ecu) + seat * 4);
    if (camera >= 3 && camera <= 6 && delta[0]) {
        float heading = remainderf(dr_float(actor + 0xd04) + delta[0] * sensitivity, 6.28318531f);
        memcpy(xbp_ram(actor + 0xd04, 4), &heading, sizeof heading);
    }
    if (desktop.trace) port_log("deathrow: look seat=%u delta=%.1f,%.1f yaw=%.4f pitch=%.4f camera=%u heading=%.4f\n",
                                seat, delta[0], delta[1], yaw, pitch, camera, dr_float(actor + 0xd04));
}

static void dr_page(XbCpu *cpu, u32 address, void *ctx)
{
    (void)address;
    (void)ctx;
    desktop.page = rd32(cpu->esp);
    desktop.menu_object = cpu->ecx;
    desktop.page_at = xbp_frame_number();
}

static int dr_lobby(void)
{
    return desktop.page == 0x39c25 && xbp_frame_number() - desktop.page_at <= 2;
}

/* EB8F0 dispatches the pause submenus first. Only the root has the three
 * wrapping rows at ED4F4..ED5A2. Send ordinary D-pad and confirm edges,
 * including online, and wait for the game to acknowledge the new row. */
static int dr_pause(HostPad *pad, PgNativeMouse m)
{
    u32 state = dr_state_ptr(), frame = xbp_frame_number();
    if (!state || rd32(state + 0xb8) != 11 || rd32(state + 0xe8) ||
        rd32(state + 0xec) || rd32(state + 0xf0) || rd32(state + 0xf4) ||
        rd32(state + 0xf8) || rd32(state + 0xd4) > 2 || !m.captured ||
        pad->buttons || m.wheel || (m.pressed & 2)) {
        desktop.pause_target = 0;
        return 0;
    }
    u32 row = rd32(state + 0xd4);
    if (m.pressed & 1) {
        if (m.x < 180 || m.x >= 460 || m.y < 170 || m.y >= 320) return 1;
        u32 target = (u32)((m.y - 170) / 50);
        desktop.pause_target = target + 1;
        desktop.pause_deadline = frame + 30;
        if (row != target) pad->buttons |= (row + 1) % 3 == target ? HOST_PAD_DOWN : HOST_PAD_UP;
        port_log("deathrow: pause row %u -> %u\n", row, target);
    }
    if (frame > desktop.pause_deadline) desktop.pause_target = 0;
    if (desktop.pause_target == row + 1) {
        pad->buttons |= HOST_PAD_A;
        desktop.pause_target = 0;
    }
    return 1;
}

static void dr_pointer(HostPad *pad, PgNativeMouse m)
{
    if (dr_pause(pad, m)) return;
    if (m.wheel) pad->buttons |= m.wheel > 0 ? HOST_PAD_UP : HOST_PAD_DOWN;
    if (m.pressed & 2) pad->buttons |= HOST_PAD_B;
    if (!(m.pressed & 1)) return;
    u32 button = HOST_PAD_A;
    if (dr_lobby()) {
        if (m.y >= 382 && m.y < 415) button = m.x < 320 ? HOST_PAD_X : HOST_PAD_Y;
        else if (m.y >= 415) button = m.x < 320 ? HOST_PAD_BACK : HOST_PAD_START;
        else if (m.x < 285) button = HOST_PAD_LEFT;
        else if (m.x > 355) button = HOST_PAD_RIGHT;
        else button = HOST_PAD_START;
    } else if (desktop.page == 0x4236b && xbp_frame_number() - desktop.page_at <= 2 &&
               m.x >= 350 && m.y >= 125 && m.y < 415) {
        if (m.y < 247) button = HOST_PAD_UP;
        else if (m.y >= 293) button = HOST_PAD_DOWN;
    }
    pad->buttons |= button;
    port_log("deathrow: pointer %.0f,%.0f lobby=%d button=%x\n", m.x, m.y, dr_lobby(), button);
}

static void dr_input(XbCpu *cpu, HostPad *pad, s8 online_motion[2])
{
    u32 state = dr_match_state();
    if (xbp_local.modal && cpu && !xbp_state_loading) {
        desktop.dx = desktop.dy = 0;
        pg_native_mouse_mode(PG_MOUSE_POINTER);
    }
    int typing = cpu && !xbp_local.modal && dr_typing();
    int look = state == 8;
    PgNativeMouse m = {0};
    int controls = port_addon_enabled("deathrow_desktop");
    if (desktop.trace && xbp_frame_number() % 20 == 0)
        port_log("deathrow: f=%u state=%u mode=%u menu=%x key=%u,%u,%u seats=%u%u%u%u view=%u boot=%u\n",
                 xbp_frame_number(), state, rd32(DR_MODE), desktop.page, rd32(DR_KEYS + 0x20),
                 rd32(DR_KEYS + 0x40), rd32(DR_KEYS), rd32(0x5653a4), rd32(0x5653a8),
                 rd32(0x5653ac), rd32(0x5653b0), rd8(0x5658cc), rd32(0x2a7b0c));
    if (!xbp_state_loading && controls) {
        pg_native_text(typing);
        pg_native_mouse_mode(look ? PG_MOUSE_LOOK : PG_MOUSE_POINTER);
        if (!pg_native_mouse(&m) || !m.captured) m = (PgNativeMouse){0};
    }
    if (!look || !cpu || !m.captured) desktop.dx = desktop.dy = 0;
    if (cpu) {
        struct { u32 cheats; int cell; char text[64]; } event = {0, -1, {0}};
        if (!xbp_state_loading) {
            event.cheats = desktop.cheats;
            desktop.cheats = 0;
            if (controls && typing) {
                pg_native_text_take(event.text, sizeof event.text);
                if (m.pressed & 1) event.cell = dr_cell(m.x, m.y);
            }
        }
        xbp_state_event(&event, sizeof event);
        if (event.cheats) dr_apply(cpu, event.cheats);
        if (desktop.shortcut && !xbp_state_loading) dr_shortcut(pad);
        if (typing && controls) {
            for (unsigned i = 0; i < sizeof event.text && event.text[i] && dr_typing(); ++i)
                dr_key(cpu, (unsigned char)event.text[i]);
            if (event.cell >= 0 && event.cell < 65) {
                wr32(DR_KEYS + 0x24, (u32)event.cell);
                pad->buttons |= HOST_PAD_A;
            }
            if (m.pressed & 2) pad->buttons |= HOST_PAD_B;
            return;
        }
    }
    if (!controls || xbp_state_loading || (cpu && xbp_local.modal)) return;
    if (look) {
        if (online_motion) {
            online_motion[0] = dr_motion(m.dx);
            online_motion[1] = dr_motion(m.dy);
        } else if (cpu && !xbp_net_active()) {
            desktop.dx += m.dx;
            desktop.dy += m.dy;
        }
        if ((m.buttons | m.pressed) & 1) pad->buttons |= HOST_PAD_B;
        if ((m.buttons | m.pressed) & 2) pad->buttons |= HOST_PAD_A;
        if (m.pressed & 4) pad->buttons |= HOST_PAD_START;
        if (desktop.trace && (m.pressed || m.dx || m.dy))
            port_log("deathrow: mouse=%x buttons=%x\n", m.buttons | m.pressed, pad->buttons);
    } else dr_pointer(pad, m);
}
