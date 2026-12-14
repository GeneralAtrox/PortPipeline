/* Calls whose generated guest bodies enter the middle of another translation
 * or the XDK packet writer. Keep the normal guest call frame and return ABI. */
static int xb_guest_override(u32 target, const TcArgs *a, u64 *r3, f64 *f1)
{
#if defined(XB_D3D_STATES_2417) && XB_D3D_STATES_2417 == 0x82755130u
    /* A second local jump table uses halfword offsets from 820dc6f0.
     * Cases 3 and 13 build a 13-tap diamond. Reuse the game's Gaussian
     * weight routine and its caller's initial weight and starting slot. */
    if (target == 0x820dc6a0u && ((u32)a->s[1] == 3u || (u32)a->s[1] == 13u)) {
        u32 dest = (u32)a->r[0], n = (u32)a->s[0];
        float dx = (float)a->f[0] / (float)(u32)a->r[1], dy = (float)a->f[0] / (float)(u32)a->r[2];
        float sum = (float)a->f[3];
        TcArgs weight = {0};
        weight.sp[0] = tc_sp - 0xe0u;
        weight.r[0] = tc_sp - 0x90u;
        weight.r[1] = tc_sp - 0x88u;
        weight.r[2] = tc_sp + 0x44u;
        wrf32d(tc_sp + 0x44u, a->f[2]);
        for (int x = -2; x <= 2; ++x) {
            int span = 2 - abs(x);
            for (int y = -span; y <= span; ++y) {
                u32 p = dest + 16u * n++;
                wrf32d(p, (float)x * dx);
                wrf32d(p + 4u, (float)y * dy);
                wrf32d(p + 12u, 1);
                if (a->r[3] != 4u) {
                    wrf32d((u32)weight.r[0], x);
                    wrf32d((u32)weight.r[1], y);
                    *f1 = tc_callf(0x820dc558u, &weight);
                }
                float value = a->r[3] == 4u ? 1.0f : (float)*f1;
                sum += value;
                wrf32d(p + 8u, value);
            }
        }
        float scale = (float)a->f[1] / sum;
        for (u32 j = 0; j < n; ++j) {
            u32 p = dest + 16u * j + 8u;
            wrf32d(p, rdf32(p) * scale);
        }
        return 1;
    }
    /* Kameo 822f9158. The byte table at 82071090 selects local basic
     * blocks using r7/r9-r11. They cannot be dispatched as functions. */
    if (target == 0x822f9158u) {
        u32 cursor = (u32)a->r[0], slot = (u32)a->r[1], p = rd32(cursor);
        if (!p) {
            p = rd32(rd32(rd32(rd32((u32)a->r[2]) + 0x44u) + 0x18u) + 12u);
            wr32(cursor, p);
        }
        u32 n = rd32(slot), mask = rd8(p) & 3u;
        *r3 = 0;
        if (n < 9u) {
            u32 group = n / 3u;
            if (!group || (group == 1u ? mask == 2u : (mask & 1u) != 0)) {
                u32 offset = group == 2u && mask == 1u ? 1u : group;
                *r3 = (rd8(p + offset) >> (7u - n % 3u)) & 1u;
            }
        }
        wr32(slot, ++n < 9u ? n : 0u);
        if (n >= 9u) wr32(cursor, p + 1u + (mask >> 1) + (mask & 1u));
        return 1;
    }
#elif defined(XB_D3D_STATES_3529)
    /* Viva's XUI wrapper converts primitives to indices and inlines the
     * BeginIndexedVertices/copy/end sequence of 8245ecb8. Use that entry
     * so its constants and both caller-owned arrays survive recording.
     * The guest packet path instead tries to flush constants at 824692d8. */
    if (target == 0x824e3a58u) {
        TcArgs draw = *a;
        u32 row = 0x820380f8u + 8u * (u32)a->r[1];
        draw.r[0] = rd32((u32)a->r[0] + 12u);
        draw.r[4] = rd32(row) * (u32)a->r[4] + rd32(row + 4u);
        return xb_lib_entry(0x8245ecb8u, &draw, r3, f1);
    }
#endif
    (void)target; (void)a; (void)r3; (void)f1;
    return 0;
}
