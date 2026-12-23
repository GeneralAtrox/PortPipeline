/* Xbox pixel container layout, private to xbp_d3d_res.c. */
/* Bits per pixel and kind of each format code: 0 not a texture format here; swz 1 swizzled, 0 linear; dxt 1/3/5 */
typedef struct FmtInfo {
    u8 bpp, swz, dxt;
} FmtInfo;

static FmtInfo fmt_info(u32 code)
{
    FmtInfo f = {0, 0, 0};
    switch (code) {
    case 0x00: case 0x01: case 0x0B: case 0x19: f.bpp = 8, f.swz = 1; break;        /* L8 AL8 P8 A8 */
    case 0x02: case 0x03: case 0x04: case 0x05: case 0x1A: case 0x27: case 0x28: case 0x29: case 0x2C: case 0x2D:
    case 0x32: case 0x38: case 0x39: f.bpp = 16, f.swz = 1; break;
    case 0x06: case 0x07: case 0x2A: case 0x2B: case 0x33: case 0x3A: case 0x3B: case 0x3C: f.bpp = 32, f.swz = 1; break;
    case 0x0C: f.bpp = 4, f.dxt = 1; break;
    case 0x0E: f.bpp = 8, f.dxt = 3; break;
    case 0x0F: f.bpp = 8, f.dxt = 5; break;
    case 0x13: case 0x1B: case 0x1F: f.bpp = 8; break;                               /* LIN_L8 LIN_AL8 LIN_A8 */
    case 0x10: case 0x11: case 0x16: case 0x17: case 0x1C: case 0x1D: case 0x20: case 0x24: case 0x25: case 0x30:
    case 0x31: case 0x35: case 0x37: case 0x3D: case 0x3E: f.bpp = 16; break;
    case 0x12: case 0x1E: case 0x2E: case 0x2F: case 0x36: case 0x3F: case 0x40: case 0x41: f.bpp = 32; break;
    default: break;
    }
    return f;
}

u32 xbp_res_type(u32 res) { return res ? (rd32(res) >> 16) & 7u : 0xFFu; }

static u32 log2u(u32 v)
{
    u32 n = 0;
    while ((1u << n) < v && n < 15u) n++;
    return n;
}

/* The five words of a pixel container (Common, Data, Lock, Format, Size) through one address check; 0 when res is not
 * one. A header without one contiguous host view is read word by word, with the scalar accessor's faults. */
static int head_words(u32 res, u32 w[5])
{
    const u8 *p;
    u32 type;
    if (!res) return 0;
    if (xbp_switched(res)) {
        w[1] = g_xd.switched[res - XBP_SWITCH_BASE].data;
        w[3] = xbp_texture_format(res), w[4] = xbp_texture_size(res);
        return 1;
    }
    p = xbp_low_ram(res, 20u) ? xbp_mem + res : xbp_ram(res, 20u);
    if (p) memcpy(w, p, 20u);
    else w[0] = rd32(res);
    type = (w[0] >> 16) & 7u;
    if (type != XR_TEX && type != XR_SURF) return 0;
    if (!p) w[1] = rd32(res + 4u), w[3] = rd32(res + 12u), w[4] = rd32(res + 16u);
    w[1] &= XBP_RAM_MASK;
    return 1;
}

int xbp_tex_head(u32 res, XbpTexHead *h)
{
    XbpTexInfo *t = &h->t;
    u32 w[5] = {0}, fmt, size;
    FmtInfo fi;
    memset(h, 0, sizeof *h);
    h->res = res;
    if (!head_words(res, w)) return 0;
    h->format = fmt = w[3], h->size = size = w[4];
    t->data = w[1];
    t->fmt = (fmt >> 8) & 0xFFu, t->levels = (fmt >> 16) & 0xFu, t->cube = (fmt >> 2) & 1u;
    fi = fmt_info(t->fmt);
    t->bpp = fi.bpp, t->swizzled = fi.swz, t->dxt = fi.dxt;
    if (size) {
        t->w = (size & 0xFFFu) + 1u, t->h = ((size >> 12) & 0xFFFu) + 1u, t->pitch = ((size >> 24) + 1u) * 64u;
    } else {
        t->w = 1u << ((fmt >> 20) & 0xFu), t->h = 1u << ((fmt >> 24) & 0xFu);
        t->pitch = t->dxt ? ((t->w + 3u) / 4u) * (t->dxt == 1 ? 8u : 16u) : t->w * t->bpp / 8u;
    }
    if (!t->levels) t->levels = 1;
    return h->ok = t->bpp != 0;
}

int xbp_tex_info(u32 res, XbpTexInfo *t)
{
    XbpTexHead h;
    int ok = xbp_tex_head(res, &h);
    *t = h.t;
    return ok;
}

/* Bytes of level L and the offset of level L from level 0, for a swizzled or block texture */
static u32 level_bytes(const XbpTexInfo *t, u32 l)
{
    u32 w = t->w >> l, h = t->h >> l;
    if (!w) w = 1;
    if (!h) h = 1;
    if (t->dxt) return ((w + 3u) / 4u) * ((h + 3u) / 4u) * (t->dxt == 1 ? 8u : 16u);
    return w * h * t->bpp / 8u;
}

u32 xbp_level_offset(const XbpTexInfo *t, u32 l)
{
    u32 off = 0;
    for (u32 i = 0; i < l && i < t->levels; i++) off += level_bytes(t, i);
    return off;
}

/* Each face holds a full mip chain, rounded up to the next 128-byte boundary. */
u32 xbp_cube_stride(const XbpTexInfo *t) { return (xbp_level_offset(t, t->levels) + 127u) & ~127u; }

static u32 level_pitch(const XbpTexInfo *t, u32 l)
{
    u32 w = t->w >> l;
    if (!t->swizzled && !t->dxt) return t->pitch;
    if (!w) w = 1;
    return t->dxt ? ((w + 3u) / 4u) * (t->dxt == 1 ? 8u : 16u) : w * t->bpp / 8u;
}
