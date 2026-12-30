/* XDK deferred render states, addressed relative to D3DRS_AMBIENT (115).
 * Keep inline writes, explicit setters and state blocks on the same mapping. */
typedef struct LightState {
    u32 index;
    u32 *field;
} LightState;

static const LightState light_states[] = {
    {92, &g_xd.table_fog[0]}, {93, &g_xd.table_fog[1]}, {94, &g_xd.table_fog[2]},
    {95, &g_xd.table_fog[3]}, {96, &g_xd.table_fog[4]}, {97, &g_xd.table_fog[5]},
    {102, &g_xd.lighting}, {105, &g_xd.color_vertex}, {111, &g_xd.diffuse_source},
    {112, &g_xd.ambient_source}, {113, &g_xd.emissive_source}, {115, &g_xd.ambient},
    {116, &g_xd.point.size}, {117, &g_xd.point.min_size}, {118, &g_xd.point.sprite},
    {119, &g_xd.point.scale}, {120, &g_xd.point.a}, {121, &g_xd.point.b},
    {122, &g_xd.point.c}, {123, &g_xd.point.max_size}
};

static u32 light_address(const LightState *state)
{
    return g_xd.ambient_guest - 115u * 4u + state->index * 4u;
}

static void sync_light_states(void)
{
    if (!g_xd.ambient_guest) return;
#if XBP_TRACK_RAM
    static const u8 *last;
    const u32 addr = light_address(light_states);
    const u32 bytes = (123u - 92u + 1u) * 4u;
    const u8 *table = xbp_low_ram(addr, bytes) ? xbp_ram(addr, bytes) : NULL;
    if (table && table == last && !xbp_light_dirty) return;
    last = table;
    if (table) {
        xbp_light_first = addr >> 12;
        xbp_light_last = (addr + bytes - 1u) >> 12;
        xbp_light_dirty = 0;
    }
#endif
    for (size_t i = 0; i < sizeof light_states / sizeof light_states[0]; i++) {
        const LightState *state = &light_states[i];
        u32 value = rd32(light_address(state));
        if (state->index == 102u) {
            if (value > 1u) continue;
            value = 2u - value; /* 0 is reserved for unknown lighting in legacy captures. */
        }
        if (*state->field != value) {
            *state->field = value;
            XBP_MARK(*state->field);
        }
    }
}

static void set_light_state(u32 index, u32 value)
{
    for (size_t i = 0; i < sizeof light_states / sizeof light_states[0]; i++) {
        const LightState *state = &light_states[i];
        if (state->index != index) continue;
        if (index == 102u) value = !!value;
        if (g_xd.ambient_guest) wr32(light_address(state), value);
        *state->field = index == 102u ? 2u - value : value;
        XBP_MARK(*state->field);
        return;
    }
}

void xbp_restore_light_states(const u8 *mask)
{
    if (!g_xd.ambient_guest) return;
    for (size_t i = 0; i < sizeof light_states / sizeof light_states[0]; i++) {
        const LightState *state = &light_states[i];
        if (mask[(const u8 *)state->field - (const u8 *)&g_xd])
            wr32(light_address(state), state->index == 102u ? *state->field == 1u : *state->field);
    }
}

static int h_material(XbCpu *c, u32 *r)
{
    const u8 *p = xbp_ram(D3A(0), sizeof g_xd.material);
    if (!p) return *r = 0x8876086Cu, 1;
    memcpy(&g_xd.material, p, sizeof g_xd.material);
    XBP_MARK(g_xd.material);
    return *r = 0, 1;
}

static int h_light(XbCpu *c, u32 *r)
{
    u32 i = D3A(0);
    const u8 *p = xbp_ram(D3A(1), sizeof(XbpLight));
    if (!p || i >= 64u) return *r = 0x8876086Cu, 1;
    memcpy(xbp_light(i), p, sizeof(XbpLight));
    XBP_MARK(*xbp_light(i));
    return *r = 0, 1;
}

static int h_light_enable(XbCpu *c, u32 *r)
{
    u32 i = D3A(0);
    if (i >= 64u) return *r = 0x8876086Cu, 1;
    u32 *mask = i < 32u ? &g_xd.lights_on : &g_xd.lights_high;
    if (D3A(1)) *mask |= 1u << (i & 31u);
    else *mask &= ~(1u << (i & 31u));
    XBP_MARK(*mask);
    return *r = 0, 1;
}
