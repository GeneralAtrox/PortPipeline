/* Sports mode 3 uses the follow centre at DC..E4, the current boom length
 * at EC and the preset at 288 (149C0F..149FFF, 14A847..14B7AD). Keep one
 * scene and HUD per retail viewport. Only the lead view follows the group. */
static void dr_write_float(u32 address, float value)
{
    u32 bits;
    memcpy(&bits, &value, sizeof bits);
    wr32(address, bits);
}

static u32 dr_body(u32 actor)
{
    u32 owner = rd32(actor + 0xdc4);
    if (!xbp_ram(owner, 4)) return 0;
    u32 body = rd32(owner);
    return xbp_ram(body, 0x8c) ? body : 0;
}

static int dr_bounds(float *x, float *z, float *distance)
{
    float left = 10000, right = -10000, near_z = 10000, far_z = -10000;
    unsigned standing = 0;
    for (u32 i = 0; i < DR_SLOTS; i++) {
        if (dr.roster.seats[i] == DR_NONE) continue;
        u32 a = dr.roster.actors[i];
        if (a != rd32(dr.match + 12 + 4*i)) return 0;
        if (rd32(a + 0xcec)) continue;
        standing++;
        u32 body = dr_body(a);
        if (!body) return 0;
        float px = dr_float(body + 0x80), pz = dr_float(body + 0x88);
        if (!(px > -10000 && px < 10000 && pz > -10000 && pz < 10000)) return 0;
        if (px < left) left = px;
        if (px > right) right = px;
        if (pz < near_z) near_z = pz;
        if (pz > far_z) far_z = pz;
    }
    if (standing < 2) return 0;
    *x = (left + right) * 0.5f;
    /* Perspective gives the near half less space. Bias the centre toward
     * the lead team's end zone, reversing the offset for the opposing view. */
    float bias = rd32(dr.roster.lead + 0xca8) ? 0.12f : -0.12f;
    *z = (near_z + far_z) * 0.5f + bias * (far_z - near_z);
    float span = right - left > far_z - near_z ? right - left : far_z - near_z;
    float length = 4.0f + span * 0.73f;
    *distance = length < 16 ? 16 : length > 34 ? 34 : length;
    return 1;
}

static void dr_camera(XbCpu *c, u32 address, XbpOrigFn orig, void *ctx)
{
    (void)address; (void)ctx;
    u32 view = rd32(c->esp + 4);
    float x, z, distance;
    if (!dr.live || !dr.shared || dr.match != rd32(DR_MATCH) ||
        view != dr.roster.view || rd8(0x5658cc) != 1 ||
        rd32(0x5634fc + dr.roster.port * 4) != 3 || rd32(view + 0x128) ||
        !dr_bounds(&x, &z, &distance)) {
        orig(c);
        return;
    }
    u32 preset = rd32(view + 0x288), length = rd32(view + 0xec);
    dr_write_float(view + 0xdc, x);
    dr_write_float(view + 0xe4, z);
    dr_write_float(view + 0x288, distance);
    dr_write_float(view + 0xec, distance);
    orig(c);
    wr32(view + 0x288, preset);
    wr32(view + 0xec, length);
    if (dr.trace && dr.tick % 30 == 0)
        port_log("deathrow_8p: frame=%u shared view=%x camera=%x centre=%.2f,%.2f distance=%.2f\n",
                 dr.frame, view, rd32(view + 0xd4), x, z, distance);
}

static void dr_hud(XbCpu *c, u32 address, void *ctx)
{
    (void)address; (void)ctx;
    if (dr.live && dr.tick % 30 == 0 && rd32(c->esp) == 0x1397b9) {
        port_log("deathrow_8p: frame=%u HUD=%x views=%u viewport=%.0f,%.0f,%.0f,%.0f draws=%u\n",
                 xbp_frame_number(), rd32(c->esp + 4), rd32(dr.match + 0x10e450),
                 g_xd.vp[0], g_xd.vp[1], g_xd.vp[2], g_xd.vp[3], g_xd.draws);
    }
}
