/* Kameo writes fresh texture headers into its command buffers every frame.
 * Resolve and fetch both identify the copy by physical page (resolved_note).
 * Keep the same host storage across those temporary headers. Bit 63 separates
 * these copies from decoded views and from objects keyed by guest address. */
static u64 resolve_texture_key(u32 guest)
{
#ifdef XB_D3D_HEADERS_2417
    u32 base = rd32(guest + HDR_BASE) & 0x1ffff000u;
    if (base) return (1ull << 63) | base;
#endif
    return guest;
}

/* The host texture for a game-made header as it was described when a command buffer recorded the call naming it (type and size from
 * header_decode then): see cb_record, SetRenderTarget */
static XbHostTex *host_tex_as(u32 guest, int depth, u32 type, u32 w, u32 h)
{
    u64 key = type == 3 && !depth ? resolve_texture_key(guest) : guest;
    return xb_gpu_tex(key, w, h, 10, depth ? 0 : (type == 4 ? 2 : 1), depth);
}

static XbHostTex *host_tex(u32 guest, int depth)
{
    XbRes *r = find_res(guest);
    u32 type, w, h;
    static u32 said[32];
    unsigned i;
    if (r) return xb_gpu_tex(guest, r->arg[0], r->arg[1], 10, depth ? 0 : strcmp(r->kind, "texture") ? 2 : 1, depth);
    if (!guest) return 0;
    type = header_decode(guest, &w, &h);
    for (i = 0; i < 32 && said[i] && said[i] != guest; i++) {}
    if (i < 32 && !said[i]) { said[i] = guest; port_log("d3d header %08x the game made: type %u, %ux%u%s\n", guest, type, w, h, depth ? ", depth" : ""); }
    return host_tex_as(guest, depth, type, w, h);
}

/* XB_DEPTH_RESOLVE: the host texture a Resolve of the depth surface copies into, R32_FLOAT (41) beside the header's RGBA16F one (xb_gpu_tex keeps
 * both shapes). A k_24_8_FLOAT fetch reads the depth as a float in .x; 16-bit float lost the low bits the fog and depth of field compare */
static XbHostTex *host_tex_zf(u32 guest)
{
    XbRes *r = find_res(guest);
    u32 w, h;
    if (r) return xb_gpu_tex(guest, r->arg[0], r->arg[1], 41, 1, 0);
    if (!guest) return 0;
    u32 type = header_decode(guest, &w, &h);
    return xb_gpu_tex(type == 3 ? resolve_texture_key(guest) : guest, w, h, 41, 1, 0);
}

/* Which host texture host_tex(guest, 0) gives, or host_tex_zf(guest) with zf set, as the header reads now: what xb_gpu_tex is asked for,
 * kept so that the same texture can be had later without the header (resolved_note). The rules are those two functions' own */
typedef struct {
    u64 key;
    u32 w, h;
    int format, target;
} XbHostTexId;

static XbHostTexId host_tex_id(u32 guest, int zf)
{
    XbHostTexId id = {0};
    XbRes *r = find_res(guest);
    id.key = guest, id.format = zf ? 41 : 10, id.target = 1;
    if (r) {
        id.w = r->arg[0], id.h = r->arg[1];
        if (!zf && strcmp(r->kind, "texture")) id.target = 2;
        return id;
    }
    u32 type = header_decode(guest, &id.w, &id.h);
    if (type == 3) id.key = resolve_texture_key(guest);
    if (!zf && type == 4) id.target = 2;
    return id;
}

static XbHostTex *host_tex_of(const XbHostTexId *id)
{
    return xb_gpu_tex(id->key, id->w, id->h, id->format, id->target, 0);
}

/* A texture the game fills through a lock. The data stays in guest memory in rows of the host's choosing (the lock tells the game the pitch), so it is linear whatever
 * the format's tiled bit says, and it becomes the host's RGBA when a draw samples it. The format word: bits 0..5 the layout, 6..7 the byte order, 18..29 three bits each
 * for which component red, green, blue and alpha read (4 is 0, 5 is 1). A component is numbered from the low end of the texel's word (82092cd0 fills an A4R4G4B4 with
 * format 0x1828004f: alpha, the top nibble, is component 3, read by the swizzle's alpha) */
static unsigned texel_bytes(u32 format)
{
    switch (format & 0x3F) {
    case 6: return 4;            /* 8_8_8_8 */
    case 15:                     /* 4_4_4_4 */
    case 3: return 2;            /* 1_5_5_5: first stop 821cbf30 under 820a5418, format 0x18280043 */
    case 2: return 1;            /* 8: first stop 821cbf30 under 82256c00 in the UI library, format 0x04900002: alpha only by the swizzle */
    }
    xb_stop("d3d_texture", "a texture format the host has no case for", format);
    return 0;
}

static void texture_upload(XbRes *r, XbHostTex *t)
{
    u32 format = r->arg[5], w = r->arg[0], h = r->arg[1], x, y, swz = format >> 18;
    unsigned layout = format & 0x3F, order = (format >> 6) & 3, k;
    u32 *rgba = (u32 *)malloc((size_t)w * h * 4);
    if ((layout == 6 && order != 2 && order != 0) || ((layout == 15 || layout == 3) && order != 1)) xb_stop("d3d_texture", "a byte order the host has no case for", format);
    for (y = 0; y < h; y++) {
        u32 row = r->data + y * r->pitch, *o = rgba + (size_t)y * w;
        for (x = 0; x < w; x++) {
            unsigned c[6], px = 0;
            if (layout == 6) {
                u32 v = order == 2 ? rd32(row + x * 4) : _byteswap_ulong(rd32(row + x * 4));
                for (k = 0; k < 4; k++) c[k] = (v >> (8 * k)) & 255;
            } else if (layout == 2) {
                for (k = 0; k < 4; k++) c[k] = rd8(row + x);
            } else if (layout == 15) {
                u32 v = rd16(row + x * 2);
                for (k = 0; k < 4; k++) c[k] = ((v >> (4 * k)) & 15) * 17;
            } else {
                u32 v = rd16(row + x * 2);
                for (k = 0; k < 3; k++) c[k] = ((v >> (5 * k)) & 31) * 255 / 31;
                c[3] = v >> 15 ? 255 : 0;
            }
            c[4] = 0;
            c[5] = 255;
            for (k = 0; k < 4; k++) {
                unsigned sel = (swz >> (3 * k)) & 7;
                px |= c[sel > 5 ? 4 : sel] << (8 * k);
            }
            o[x] = px;
        }
    }
    xb_gpu_upload(t, rgba, w * 4);
    free(rgba);
}
