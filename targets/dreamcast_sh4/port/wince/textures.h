/* Video-memory textures have a surface and a texture interface with a
 * shared lifetime. Reserve the front and back buffers before looking
 * for a free range in the PVR's 64-bit texture window. */
#ifndef DC_CE_TEXTURES_H
#define DC_CE_TEXTURES_H

enum { TEX_COUNT = 1024, TEX_METHODS = 48 };
static u32 texture_base;
static struct CeTexture {
    u32 refs, address, bytes, desc[31];
    int locked;
} textures[TEX_COUNT];

static u32 texture_space(u32 size)
{
    u32 start = 0xa4000000u + BUFFER_COUNT * BUFFER_BYTES;
    while (start <= 0xa4800000u - size) {
        u32 next = start;
        for (u32 i = 0; i < TEX_COUNT; i++) {
            const struct CeTexture *t = &textures[i];
            if (t->refs && t->address < start + size && t->address + t->bytes > next)
                next = t->address + t->bytes;
        }
        if (next == start) return start;
        start = next;
    }
    return 0;
}

static u32 texture_method(u32 index, const PortTcArgs *args)
{
    static const GUID surface4 = {0xb2b8630, 0xad35, 0x11d0, {0x8e, 0xa6, 0, 0x60, 0x97, 0x97, 0xea, 0x5b}};
    static const GUID texture2 = {0x93281502, 0x8cf8, 0x11d0, {0x89, 0xab, 0, 0xa0, 0xc9, 5, 0x41, 0x29}};
    const u32 *r = args->r;
    u32 which = index / TEX_METHODS, method = index % TEX_METHODS;
    struct CeTexture *t = &textures[which / 2u];
    if (!t->refs || r[0] != texture_base + which * 4u) {
        port_exit("invalid DirectDraw texture", PORT_EXIT_FAILED);
        return 0;
    }
    if (!method) {
        const GUID *id = ce_span(r[1], sizeof *id);
        u32 *out = ce_span(r[2], 4);
        *out = 0;
        if (!memcmp(id, &texture2, sizeof *id)) *out = r[0] | 4u;
        else if (!memcmp(id, &surface4, sizeof *id) || !memcmp(id, &ce_unknown, sizeof *id)) *out = r[0] & ~4u;
        else return (u32)E_NOINTERFACE;
        t->refs++;
        return 0;
    }
    if (method == 1) return ++t->refs;
    if (method == 2) return --t->refs;
    if (!(which & 1u)) {
        switch (method) {
        case 14: /* GetCaps */
            memcpy(ce_span(r[1], 16), t->desc + 26, 16);
            return 0;
        case 21: /* GetPixelFormat */
            memcpy(ce_span(r[1], 32), t->desc + 18, 32);
            return 0;
        case 22: /* GetSurfaceDesc */
        case 25: { /* Lock */
            int lock = method == 25;
            /* CE applications can request the native VQ layout through
             * DDPF_COMPRESSED at creation and use a plain Lock. */
            if (lock && (r[1] || args->s[4])) break;
            u32 *out = ce_span(r[lock ? 2 : 1], sizeof t->desc);
            if (*out != sizeof t->desc) return (u32)E_INVALIDARG;
            if (lock && t->locked) return 0x887601aeu;
            memcpy(out, t->desc, sizeof t->desc);
            if (lock) {
                t->locked = 1;
                out[1] |= 0x800;
                out[9] = t->address;
            }
            return 0;
        }
        case 24: return 0; /* IsLost */
        case 32: /* Unlock */
            if (!t->locked || r[1]) return (u32)E_INVALIDARG;
            port_vram_sync();
            t->locked = 0;
            return 0;
        }
    }
    port_log("Windows CE: unresolved texture %u method %u, args %08x %08x %08x\n",
             which, method, r[1], r[2], r[3]);
    port_exit("missing Windows CE texture operation", PORT_EXIT_FAILED);
    return 0;
}

static u32 create_texture(const u32 *desc, u32 result)
{
    u32 w = desc[3], h = desc[2], bits = desc[21];
    if (!result || !w || !h || w > 1024 || h > 1024 || desc[18] != 32 ||
        (bits != 16 && bits != 32 && bits != 8 && bits != 4)) return (u32)E_INVALIDARG;
    u32 pitch = ((w * bits + 31u) >> 5) * 4u;
    u32 bytes = (pitch * h + 31u) & ~31u;
    if (desc[19] & 0x80u) { /* DDLOCK_COMPRESSED: 256 codewords and one index per 2x2 block */
        if (bits != 16 || w < 8 || h < 8 || (w & (w - 1)) || (h & (h - 1))) return (u32)E_INVALIDARG;
        pitch = w / 2u;
        u32 total = 2048;
        for (u32 level = w * h / 4u; level; level /= 4u) total += level;
        bytes = (total + 1u + 31u) & ~31u; /* reserve the complete mip chain */
    }
    u32 address = texture_space(bytes);
    if (!address) return 0x8876017cu; /* DDERR_OUTOFVIDEOMEMORY */
    if (!texture_base) texture_base = com_create(TEX_COUNT * 2, TEX_METHODS, texture_method);
    if (!texture_base) return (u32)E_OUTOFMEMORY;
    for (u32 i = 0; i < TEX_COUNT; i++) {
        struct CeTexture *t = &textures[i];
        if (t->refs) continue;
        memcpy(t->desc, desc, sizeof t->desc);
        t->desc[26] |= 0x4000; /* DDSCAPS_VIDEOMEMORY */
        t->desc[1] |= 8; /* DDSD_PITCH */
        t->desc[4] = pitch;
        t->address = address;
        t->bytes = bytes;
        t->locked = 0;
        t->refs = 1;
        *(u32 *)ce_span(result, 4) = texture_base + 8u * i;
        port_log("Windows CE: %ux%u %u-bit texture at %08x\n", w, h, bits, address);
        return 0;
    }
    port_log("Windows CE: exhausted %u live texture interfaces\n", TEX_COUNT);
    return (u32)E_OUTOFMEMORY;
}
#endif
