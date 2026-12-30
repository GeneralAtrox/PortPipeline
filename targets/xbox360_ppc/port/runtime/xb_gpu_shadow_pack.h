/* Renegade Ops packs a 1024-square 24_8 shadow resolve into 16-bit
 * samples with an export-only vertex draw. The depth resolve lives on
 * the GPU. Its guest vertex stream cannot supply the resolved pixels.
 * Retain the float depth view at render resolution for the subsequent
 * PCF fetch. The same memory holds a quarter-sized colour resolve later. */
static XbHostTex *s_pack_depth, *s_shadow_depth;
static unsigned s_pack_frame, s_shadow_frame;
static u32 s_shadow_base;

static void shadow_export(const u32 *words, unsigned count, unsigned nverts)
{
    const unsigned samples = 1024u * 1024u;
    u32 first = ~0u, last = 0;
    s_shadow_depth = 0;
    if (s_pack_frame != s_frames || !s_pack_depth || s_pack_depth->w != s_pack_depth->h ||
        count != samples / 2 || nverts != samples / 32) return;
    for (unsigned i = 0; i < count; i++) {
        u32 at = words[2 + 2 * i];
        if (at < first) first = at;
        if (at > last) last = at;
    }
    if ((first & 0xfffu) || last - first != samples * 2 - 4) return;
    s_shadow_depth = s_pack_depth;
    s_shadow_frame = s_frames;
    s_shadow_base = first;
}

static void shadow_fetch(void)
{
    static int said;
    if (!s_shadow_depth || s_frames != s_shadow_frame) return;
    for (unsigned i = 0; i < 16; ++i) {
        const u32 *fetch = xb_slot_fetch[i];
        if (!s_tex[i] || !xb_slot_fetch_w05[i][2] || (fetch[0] & 63u) != 24 ||
            (fetch[0] & 0x1ffff000u) != s_shadow_base ||
            (fetch[1] & 0x3ffffffu) != ((1023u << 13) | 1023u)) continue;
        xb_gpu_bind_texture(i, s_shadow_depth, s_tex_guest[i]);
        if (!said++) port_log("d3d packed shadow at %08x: slot %u uses %ux%u resolved depth\n",
                              s_shadow_base, i, s_shadow_depth->w, s_shadow_depth->h);
    }
}
