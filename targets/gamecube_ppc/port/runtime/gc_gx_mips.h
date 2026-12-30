/* GX memory textures for live draws and captures. The guest supplies a complete, tiled
 * image for each mip, including edge padding down to the last 1x1 level.
 * Nearest existing: gc_gx_texcache.c owns the texture and sampler lifetimes. */
#ifndef GC_GX_MIPS_H
#define GC_GX_MIPS_H

/* A sampler for MODE0's low byte: wrap s (bits 0..1), wrap t (2..3), magnification linear (4), minification linear (7) */
static ID3D11SamplerState *base_sampler(u32 mode0)
{
    static const D3D11_TEXTURE_ADDRESS_MODE wrap[4] = {D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_WRAP,
                                                       D3D11_TEXTURE_ADDRESS_MIRROR, D3D11_TEXTURE_ADDRESS_WRAP};
    u32 k = mode0 & 0xFFu;
    if (!s_samp[k]) {
        D3D11_SAMPLER_DESC d;
        int mag = k >> 4 & 1u, min = k >> 7 & 1u;
        memset(&d, 0, sizeof d);
        d.Filter = mag ? (min ? D3D11_FILTER_MIN_MAG_MIP_LINEAR : D3D11_FILTER_MIN_POINT_MAG_LINEAR_MIP_POINT)
                       : (min ? D3D11_FILTER_MIN_LINEAR_MAG_MIP_POINT : D3D11_FILTER_MIN_MAG_MIP_POINT);
        d.AddressU = wrap[k & 3u], d.AddressV = wrap[k >> 2 & 3u], d.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        d.MaxLOD = D3D11_FLOAT32_MAX, d.ComparisonFunc = D3D11_COMPARISON_NEVER;
        ID3D11Device_CreateSamplerState(g_gfx.dev, &d, &s_samp[k]);
    }
    return s_samp[k];
}

static u32 mip_extent(u32 n, u32 i) { return (n >> i) ? n >> i : 1u; }

static u32 mip_chain(u32 fmt, u32 w, u32 h, u32 mode0, u32 mode1, u32 *bytes)
{
    u32 levels = 1;
    if ((mode0 & 0x60u) && *bytes) {
        u32 last = (((mode1 >> 8) & 255u) + 15u) >> 4;
        while (levels <= last && ((w | h) >> levels)) {
            *bytes += gx_tex_bytes(fmt, mip_extent(w, levels), mip_extent(h, levels));
            ++levels;
        }
    }
    return levels;
}

/* Only the layout arithmetic is reusable. Revisit RAM, TLUT, EFB copies,
 * samplers and the texture store on every bind, including captures. */
static u32 mip_layout(u32 image, u32 mode, u32 lod, u32 *base, u32 *bytes)
{
    static struct Layout { u32 image, last, base, bytes, levels; } cache[64];
    u32 last = (mode & 0x60u) ? (lod >> 8) & 255u : 0u;
    u32 slot = ((image ^ (last << 24)) * 2654435761u) >> 26;
    struct Layout *p = &cache[slot];
    if (!p->levels || p->image != image || p->last != last) {
        u32 w = (image & 1023u) + 1u, h = (image >> 10 & 1023u) + 1u, fmt = image >> 20 & 15u;
        p->image = image;
        p->last = last;
        p->bytes = p->base = gx_tex_bytes(fmt, w, h);
        p->levels = mip_chain(fmt, w, h, mode, lod, &p->bytes);
    }
    *base = p->base;
    *bytes = p->bytes;
    return p->levels;
}

/* MODE0 bits 5..6 select the mip filter. LOD bias is signed with five
 * fractional bits. MODE1's min and max have four fractional bits. */
static ID3D11SamplerState *mip_sampler(u32 mode0, u32 mode1)
{
    static const D3D11_TEXTURE_ADDRESS_MODE wrap[4] = {D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_WRAP,
                                                       D3D11_TEXTURE_ADDRESS_MIRROR, D3D11_TEXTURE_ADDRESS_WRAP};
    static struct { u32 key; ID3D11SamplerState *state; } samplers[1024];
    u32 k = mode0 & 0xffu;
    u32 key = k | ((mode0 >> 9 & 255u) << 8) | (mode1 << 16);
    u32 slot = (key * 2654435761u) >> 22;
    for (u32 i = 0; i < _countof(samplers); ++i, slot = (slot + 1) & 1023u) {
        if (samplers[slot].state) {
            if (samplers[slot].key == key) return samplers[slot].state;
            continue;
        }
        D3D11_SAMPLER_DESC d = {0};
        d.Filter = D3D11_ENCODE_BASIC_FILTER((k >> 7) & 1u, (k >> 4) & 1u, (k >> 6) & 1u, 0);
        d.AddressU = wrap[k & 3u], d.AddressV = wrap[k >> 2 & 3u], d.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        d.ComparisonFunc = D3D11_COMPARISON_NEVER;
        d.MipLODBias = (s8)(mode0 >> 9) / 32.0f;
        d.MaxLOD = (mode1 >> 8 & 255u) / 16.0f;
        d.MinLOD = (mode1 & 255u) / 16.0f;
        if (d.MinLOD > d.MaxLOD) d.MinLOD = d.MaxLOD;
        samplers[slot].key = key;
        ID3D11Device_CreateSamplerState(g_gfx.dev, &d, &samplers[slot].state);
        return samplers[slot].state;
    }
    return base_sampler(mode0);
}

/* Every level decoded into the entry's surface */
static void upload(Tex *t, const u8 *src, const u8 *tlut)
{
    for (u32 i = 0; i < t->k.levels; ++i) {
        u32 w = mip_extent(t->k.w, i), h = mip_extent(t->k.h, i);
        gx_tex_decode(s_rgba, src, t->k.fmt, w, h, tlut, t->k.tlut);
        /* Compare adjacent decoded texels once per upload, including alpha.
         * Tiled padding, compression and unused palette entries do not matter.
         * EFB copies and mip chains are not known to be uniform. */
        if (!i) t->solid = t->k.levels == 1u && !memcmp(s_rgba, s_rgba + 4, 4u * (w * h - 1u));
        ID3D11DeviceContext_UpdateSubresource(g_gfx.ctx, (ID3D11Resource *)t->tex, i, NULL, s_rgba, w * 4, 0);
        src += gx_tex_bytes(t->k.fmt, w, h);
    }
}
#endif
