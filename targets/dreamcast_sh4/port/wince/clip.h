/* The CE perspective transform uses W = 1 at the near plane. Clip
 * before dividing so the TA never sees a strip crossing the camera. */
#ifndef DC_CE_CLIP_H
#define DC_CE_CLIP_H
typedef struct {
    f32 x, y, w, u, v;
    u32 color, offset;
} CePoint;

static u32 lerp_argb(u32 a, u32 b, f32 t)
{
    u32 result = 0;
    for (u32 i = 0; i < 32; i += 8) {
        f32 x = (f32)((a >> i) & 255u), y = (f32)((b >> i) & 255u);
        result |= (u32)(x + (y - x) * t + 0.5f) << i;
    }
    return result;
}

static CePoint near_point(const CePoint *a, const CePoint *b)
{
    f32 t = (1.0f - a->w) / (b->w - a->w);
    CePoint p = {a->x + (b->x - a->x)*t, a->y + (b->y - a->y)*t, 1.0f,
                 a->u + (b->u - a->u)*t, a->v + (b->v - a->v)*t,
                 lerp_argb(a->color, b->color, t), lerp_argb(a->offset, b->offset, t)};
    return p;
}

static u32 *clip_triangle(u32 *out, const CePoint *strip, u32 odd)
{
    CePoint poly[4];
    u32 n = 0;
    const CePoint *a = strip + 2;
    for (u32 i = 0; i < 3; i++) {
        const CePoint *b = strip + (i < 2 ? i ^ odd : 2);
        if ((a->w >= 1) != (b->w >= 1)) poly[n++] = near_point(a, b);
        if (b->w >= 1) poly[n++] = *b;
        a = b;
    }
    for (u32 i = 2; i < n; i++) {
        for (u32 j = 0; j < 3; j++, out += 8) {
            const CePoint *p = poly + (j ? i + j - 2 : 0);
            f32 inv = 1.0f / p->w;
            out[0] = j == 2 ? 0xf0000000u : 0xe0000000u;
            out[1] = port_tx_f2u(p->x * inv);
            out[2] = port_tx_f2u(p->y * inv);
            out[3] = port_tx_f2u(inv);
            out[4] = port_tx_f2u(p->u);
            out[5] = port_tx_f2u(p->v);
            out[6] = p->color;
            out[7] = p->offset;
        }
    }
    return out;
}
#endif
