// The PowerVR's pixel pipeline for one batch of triangles, compiled by fxc at build time (CMakeLists.txt).
//
// Vertices arrive in 640x480 screen space with z = 1/w (a frame wider or taller than 4:3: the screen is its middle). The vertex
// shader rebuilds clip space with W = 1/z, so the rasterizer interpolates UVs and colours perspective-correct as the
// PowerVR does, and writes depth = z * scale (scale: 1 / the frame's largest 1/w), which keeps "greater" meaning
// nearer. The pixel shader applies the TSP word of its batch: texture/shading instruction, alpha use, offset colour,
// fog (table, per vertex, table mode 2) and the punch-through alpha test.

cbuffer Frame : register(b0)
{
    float depth_scale;
    float fog_density;   // FOG_DENSITY as a float: mantissa / 128 * 2^exponent
    float punch_ref;     // PT_ALPHA_REF / 255
    float shadow_alpha;  // 1 - FPU_SHAD_SCALE's intensity / 256 (cheap shadow)
    float4 fog_color;    // FOG_COL_RAM
    float4 fog_vertex, clamp_min, clamp_max;
    uint4 fog_table[32]; // FOG_TABLE: 128 entries, (this density << 8) | the next one's
    float4 wide;         // x, y: 1 / port_widescreen(), 1 / port_tallscreen(): the screen's share of the frame's width, height
};

struct Batch { uint isp, tsp, tcw, flags; };
StructuredBuffer<Batch> batches : register(t1);
Texture2D tex : register(t0);
SamplerState smp : register(s0);

#define BF_TEXTURE 1u
#define BF_OFFSET 2u
#define BF_PUNCH 4u
#define TSP_USE_ALPHA (1u << 20)
#define TSP_IGNORE_TEX_ALPHA (1u << 19)

struct VSIn
{
    float3 pos : POSITION;
    float2 uv : TEXCOORD0;
    float4 base : COLOR0;
    float4 off : COLOR1;
    uint batch : BATCH;
};

struct PSIn
{
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
    float4 base : COLOR0;
    float4 off : COLOR1;
    noperspective float invw : TEXCOORD1;
    nointerpolation uint batch : BATCH;
};

PSIn vs_main(VSIn i)
{
    PSIn o;
    float w = 1.0 / i.pos.z;
    o.pos = float4((i.pos.x / 320.0 - 1.0) * wide.x * w, (1.0 - i.pos.y / 240.0) * wide.y * w, i.pos.z * depth_scale * w, w);
    o.uv = i.uv;
    o.base = i.base;
    o.off = i.off;
    o.invw = i.pos.z;
    o.batch = i.batch;
    return o;
}

// An in-between frame blended on the GPU (pvr_blend_gpu.c, --interp-gpu on): each vertex t of the way from where the
// scene before had it (stream 1, pvr_blend_from) to where it is now, as the CPU's pvr_blend_vertices puts it.
cbuffer Blend : register(b1)
{
    float4 blend_t; // x: t; y: 1 to blend positions in (x w, y w, w), w = 1/z (--interp-parts, pvr_parts_blend)
};

struct VSFrom
{
    float3 pos : POSITION1;
    float2 uv : TEXCOORD1;
    float4 base : COLOR2;
    float4 off : COLOR3;
};

PSIn vs_blend(VSIn i, VSFrom f)
{
    float t = blend_t.x;
    if (blend_t.y != 0.0) {
        float3 a = float3(f.pos.xy, 1.0) / f.pos.z, b = float3(i.pos.xy, 1.0) / i.pos.z, h = lerp(a, b, t);
        i.pos = float3(h.xy / h.z, 1.0 / h.z);
    } else {
        i.pos = lerp(f.pos, i.pos, t);
    }
    i.uv = lerp(f.uv, i.uv, t);
    i.base = lerp(f.base, i.base, t);
    i.off = lerp(f.off, i.off, t);
    return vs_main(i);
}

// The table's entry for 1/w * density: its float exponent picks 16 entries, the top mantissa bits one of them, and
// the rest of the mantissa blends towards the next.
float fog_lookup(float invw)
{
    float z = clamp(invw * fog_density, 1.0, 255.9999);
    float e = floor(log2(z));
    float m = z * 16.0 / exp2(e) - 16.0;
    uint idx = (uint)(e * 16.0 + floor(m));
    uint entry = fog_table[idx >> 2][idx & 3u];
    return lerp((float)(entry >> 8) / 255.0, (float)(entry & 255u) / 255.0, frac(m));
}

// The batch's colour for one pixel, before the punch-through test and the blend. scale: the cheap shadow's intensity
// on a shadow receiver (ps_receiver), applied after texturing and the offset colour, before the colour clamp and fog,
// as the PowerVR shades; 1 elsewhere.
float4 shade_scaled(PSIn i, Batch b, float scale)
{
    float4 col = i.base;
    float4 c;
    uint fog = (b.tsp >> 22) & 3u;
    if (!(b.tsp & TSP_USE_ALPHA))
        col.a = 1.0;
    c = fog == 3u ? float4(fog_color.rgb, fog_lookup(i.invw)) : col;
    col = c;
    if (b.flags & BF_TEXTURE) {
        float4 t = tex.Sample(smp, i.uv);
        uint instr = (b.tsp >> 6) & 3u;
        if (b.tsp & TSP_IGNORE_TEX_ALPHA)
            t.a = 1.0;
        if (instr == 0u)
            c = t;
        else if (instr == 1u)
            c = float4(t.rgb * col.rgb, t.a);
        else if (instr == 2u)
            c = float4(lerp(col.rgb, t.rgb, t.a), col.a);
        else
            c = t * col;
        if (b.flags & BF_OFFSET)
            c.rgb += i.off.rgb;
    }
    c.rgb *= scale;
    if (b.tsp & (1u << 21)) c = clamp(c, clamp_min, clamp_max);
    if (fog == 0u)
        c.rgb = lerp(c.rgb, fog_color.rgb, fog_lookup(i.invw));
    else if (fog == 1u && (b.flags & BF_OFFSET))
        c.rgb = lerp(c.rgb, fog_vertex.rgb, i.off.a);
    return saturate(c);
}

float4 shade(PSIn i, Batch b)
{
    return shade_scaled(i, b, 1.0);
}

#ifdef PVR_CHAN
// --qa-channel-dump (pvr_chan.c; built with PVR_CHAN): one value of the pixel in place of its
// colour. The alpha test, clip and depth stay as drawn, so every channel covers the same pixels.
cbuffer Chan : register(b2)
{
    uint chan_mode; // 0 normal, 1 isolated (the final colour), 2 texture, 3 base, 4 offset, 5 fog factor, 6 alpha
};

float3 chan_tap(PSIn i, Batch b, float4 c)
{
    uint fog = (b.tsp >> 22) & 3u;
    float3 t = tex.Sample(smp, i.uv).rgb;
    if (chan_mode == 2u) return (b.flags & BF_TEXTURE) ? t : float3(1.0, 1.0, 1.0);
    if (chan_mode == 3u) return i.base.rgb;
    if (chan_mode == 4u) return i.off.rgb;
    if (chan_mode == 5u) {
        if (fog == 0u || fog == 3u) return fog_lookup(i.invw);
        return fog == 1u && (b.flags & BF_OFFSET) ? i.off.a : 0.0;
    }
    return chan_mode == 6u ? c.aaa : c.rgb;
}
#endif

float4 ps_main(PSIn i) : SV_Target
{
    Batch b = batches[i.batch];
    float4 c = shade(i, b);
    if ((b.flags & BF_PUNCH) && c.a < punch_ref)
        discard;
#ifdef PVR_CHAN
    c.rgb = chan_tap(i, b, c);
#endif
    return c;
}

// Cheap shadow on an opaque or punch-through receiver (pvr_modvol.c): the batch drawn again where it is the visible
// surface inside a volume, its colour scaled by the intensity before the colour clamp and fog.
float4 ps_receiver(PSIn i) : SV_Target
{
    Batch b = batches[i.batch];
    float4 c = shade_scaled(i, b, 1.0 - shadow_alpha);
    if ((b.flags & BF_PUNCH) && c.a < punch_ref)
        discard;
    return c;
}

// The --pvr-debug shadowflag and shadowvol views (pvr_modvol.c): over the shadow pixels inside a modifier volume,
// blended as source alpha / inverse source alpha, black at 1 - intensity leaves the colour scaled by the intensity.
float4 ps_shadow() : SV_Target
{
    return float4(0.0, 0.0, 0.0, shadow_alpha);
}

#ifdef PICK_PASS
#include "scrub_pick_prelude.hlsli" // written from port/base/scrub_pick_hlsl.h by pvr/tools/pick_prelude.py

// The Scrubber's draw-id pass (scrub_pick.h, pvr_scrub.c): ps_main's shading and tests, then the draw's id into the pick
// targets for each pixel that passes the depth test (early, so a hidden pixel leaves nothing); no colour output.
[earlydepthstencil]
void ps_pick(PSIn i)
{
    Batch b = batches[i.batch];
    float4 c = shade(i, b);
    if ((b.flags & BF_PUNCH) && c.a < punch_ref)
        discard;
    scrub_pick_write(i.pos, c.a);
}
#endif
