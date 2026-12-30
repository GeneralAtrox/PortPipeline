/* ISP background parameters use the 32-bit VRAM view, with alternate
 * words of texture memory in its two 4 MiB banks. */
static u32 bg_word(u32 address)
{
    u32 value, offset = (address & 0x3ffffcu) * 2u + ((address >> 20) & 4u);
    memcpy(&value, pvr_vram() + offset, sizeof value);
    return value;
}

static void kamui_background(const volatile u32 *r)
{
    u32 tag = r[R(0x005f808cu)];
    u32 base = (r[R(0x005f8020u)] & 0xf00000u) + ((tag >> 3) & 0x1fffffu) * 4u;
    u32 skip = (tag >> 24) & 7u;
    if ((tag & 0x08000000u) && (r[R(0x005f8074u)] & 0x100u)) skip *= 2u;
    u32 stride = (3u + skip) * 4u;
    u32 vertex = base + 12u + (tag & 7u) * stride;
    f32 xyz[3][3] = {{0}};
    u32 color[3] = {0};
    port_vram_sync(); /* include CPU stores through the 32-bit view */

    /* The renderer clears to the plane's first colour. Textured planes
     * need a draw of their own. Do not interpret UVs as packed ARGB. */
    if (skip && !(bg_word(base) & 0x02000000u)) {
        u32 bits = r[R(0x005f8088u)];
        f32 depth;
        memcpy(&depth, &bits, sizeof depth);
        /* Keep coplanar distant geometry visible, as in Flycast's FillBGP. */
        depth = bits < 0x7f800000u && depth > 1e-6f ? depth - 1e-6f : 0.0f;
        for (u32 i = 0; i < 3; i++, vertex += stride) {
            xyz[i][2] = depth;
            color[i] = bg_word(vertex + 12u);
        }
    }
    (dc_host.background ? dc_host.background : pvr_set_background)(xyz, color);
}
