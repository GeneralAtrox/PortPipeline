"""Vertex memory exports for shader_extra.py and shader_convert.py.

Keep one word writer per export block. Unrolling all five possible outputs and
four words in every format replicated the UAV operations across each branch,
making FXC spend minutes compiling a single shader with several export blocks.
"""
MX_FLUSH = "    xb_mx_flush(xb_eA, xb_eM0, xb_eM1, xb_eM2, xb_eM3, xb_eM4, xb_mxw); xb_mxw = 0u;"
# Formats written (ColorFormat): 6 8_8_8_8, 7 2_10_10_10, 25 16_16, 26 16_16_16_16, 31 16_16_FLOAT, 32 16_16_16_16_FLOAT, 36 32_FLOAT,
# 37 32_32_FLOAT, 38 32_32_32_32_FLOAT; any other writes nothing, as Xenia. Number format (s.z bits 16..18): 0 unsigned fraction, 1 signed
# fraction, 2 unsigned integer, 3 signed integer. Byte order (s.z bits 0..2): 1 8in16, 2 8in32, 3 16in32, 4 8in64, 5 8in128.
MX_FN = r"""RWByteAddressBuffer xb_mx : register(u4);
void xb_mx_record(uint at, uint v)
{
    uint bytes, i;
    xb_mx.GetDimensions(bytes);
    xb_mx.InterlockedAdd(0u, 1u, i);
    if (i < (bytes - 8u) / 8u) xb_mx.Store2(8u + 8u * i, uint2(at & 0x1FFFFFFCu, v));
}
uint xb_mx_sw(uint v, uint e)
{
    if (e == 1u) return ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
    if (e == 2u || e >= 4u) return (v << 24) | ((v & 0xFF00u) << 8) | ((v >> 8) & 0xFF00u) | (v >> 24);
    if (e == 3u) return (v << 16) | (v >> 16);
    return v;
}
uint xb_mx_c(float v, uint nf, uint b)
{
    uint m = (1u << b) - 1u;
    if (nf == 1u) return (uint)(int)round(clamp(v, -1.0, 1.0) * (float)(m >> 1)) & m;
    if (nf == 2u) return (uint)v & m;
    if (nf == 3u) return (uint)(int)v & m;
    return (uint)round(saturate(v) * (float)m) & m;
}
void xb_mx_w(uint at, uint4 d, uint n, uint e)
{
    [loop] for (uint k = 0u; k < n; k++) {
        uint j = (e == 4u && n >= 2u) ? (k ^ 1u) : (e == 5u && n == 4u) ? (k ^ 3u) : k;
        xb_mx_record(at + 4u * j, xb_mx_sw(d[k], e));
    }
}
void xb_mx_put(float4 ea, float4 v, uint k)
{
    uint4 s = asuint(ea);
    uint e = s.z & 7u, f = (s.z >> 8) & 63u, nf = (s.z >> 16) & 7u, i = (s.y & 0x7FFFFFu) + k, at = (s.x & 0x3FFFFFFFu) << 2;
    if (((s.z >> 19) & 1u) != 0u && (f == 6u || f == 7u || f == 26u || f == 32u || f == 38u)) v = v.zyxw;
    uint4 data = asuint(v);
    uint words = 1u;
    if (f == 6u || f == 7u) {
        uint bits = f == 6u ? 8u : 10u;
        data.x = xb_mx_c(v.x, nf, bits) | (xb_mx_c(v.y, nf, bits) << bits) |
                 (xb_mx_c(v.z, nf, bits) << (2u * bits)) | (xb_mx_c(v.w, nf, 32u - 3u * bits) << (3u * bits));
    } else if (f == 25u || f == 26u) {
        data.x = xb_mx_c(v.x, nf, 16u) | (xb_mx_c(v.y, nf, 16u) << 16);
        data.y = xb_mx_c(v.z, nf, 16u) | (xb_mx_c(v.w, nf, 16u) << 16);
        words = f == 25u ? 1u : 2u;
    } else if (f == 31u || f == 32u) {
        data.xy = f32tof16(v.xz) | (f32tof16(v.yw) << 16);
        words = f == 31u ? 1u : 2u;
    } else if (f >= 36u && f <= 38u) {
        words = 1u << (f - 36u);
    } else return;
    xb_mx_w(at + 4u * words * i, data, words, e);
}
void xb_mx_flush(float4 ea, float4 m0, float4 m1, float4 m2, float4 m3, float4 m4, uint w)
{
    float4 values[5] = {m0, m1, m2, m3, m4};
    [loop] for (uint k = 0u; k < 5u; k++)
        if ((w & (1u << k)) != 0u) xb_mx_put(ea, values[k], k);
}"""
