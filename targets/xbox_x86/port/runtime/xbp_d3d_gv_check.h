/* Measurement only (XBP_GV_CHECK=1): a GPU-vertex draw's shader outputs, streamed out and compared
 * with the CPU path's host vertices for the same vertices; the first mismatch of a draw is logged. */
static struct { void *vs; ID3D11GeometryShader *gs; } s_chk[64];
static u32 s_chk_n;
static ID3D11Buffer *s_chk_so, *s_chk_read;
#define CHK_STRIDE 120u
#define CHK_MAX 65536u

static int gv_check_on(void)
{
    static int on = -1;
    if (on < 0) { char e[16] = {0}; GetEnvironmentVariableA("XBP_GV_CHECK", e, sizeof e); on = e[0] == '1'; }
    return on;
}

static void gv_check_made(void *vs, const void *code, u32 bytes)
{
    static const D3D11_SO_DECLARATION_ENTRY d[] = {
        {0, "SV_Position", 0, 0, 4, 0}, {0, "TEXCOORD", 0, 0, 2, 0}, {0, "TEXCOORD", 1, 0, 4, 0}, {0, "TEXCOORD", 2, 0, 2, 0},
        {0, "TEXCOORD", 3, 0, 2, 0}, {0, "TEXCOORD", 4, 0, 2, 0}, {0, "TEXCOORD", 6, 0, 4, 0},
        {0, "TEXCOORD", 7, 0, 1, 0}, {0, "COLOR", 0, 0, 4, 0}, {0, "COLOR", 1, 0, 4, 0}, {0, "TEXCOORD", 8, 0, 1, 0}};
    UINT stride = CHK_STRIDE;
    if (!gv_check_on() || !vs || s_chk_n == 64u) return;
    if (SUCCEEDED(ID3D11Device_CreateGeometryShaderWithStreamOutput(g_gfx.dev, code, bytes, d, 11, &stride, 1, D3D11_SO_NO_RASTERIZED_STREAM, NULL, &s_chk[s_chk_n].gs)))
        s_chk[s_chk_n++].vs = vs;
    if (!s_chk_so) {
        D3D11_BUFFER_DESC b = {0};
        b.ByteWidth = CHK_STRIDE * CHK_MAX, b.Usage = D3D11_USAGE_DEFAULT, b.BindFlags = D3D11_BIND_STREAM_OUTPUT;
        ID3D11Device_CreateBuffer(g_gfx.dev, &b, NULL, &s_chk_so);
        b.Usage = D3D11_USAGE_STAGING, b.BindFlags = 0, b.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Device_CreateBuffer(g_gfx.dev, &b, NULL, &s_chk_read);
    }
}

static u32 chk_byte(float f) { return (u32)(f * 255.0f + 0.5f); }

static u64 s_chk_draws, s_chk_vertices, s_chk_bad;

/* All of a host vertex's fields against the shader's outputs: SV_Position, the four coordinate sets (after the CPU's
 * texel scaling and Hor+ widening, as hv_buffers makes them), texZ, texQ, raw fog, point size, both colours */
static void gv_check(ID3D11DeviceContext *c, int pre, int wide, const XbpTexInfo *ti, u32 slots, int keep_uv)
{
    const XbpGvDraw *g = g_xbp_gv;
    u32 n = g->gather ? g->gathered : g->span, j = 0;
    D3D11_MAPPED_SUBRESOURCE m;
    UINT zero = 0;
    static XbpHv *ref;
    static u32 cap;
    if (!g->check || !s_chk_so || !s_chk_read || n > CHK_MAX) return;
    while (j < s_chk_n && s_chk[j].vs != g->vs) j++;
    if (j == s_chk_n) return;
    if (n > cap) { free(ref); if (!(ref = (XbpHv *)malloc(sizeof *ref * n))) { cap = 0; return; } cap = n; }
    memcpy(ref, g->check, sizeof *ref * n);
    if (wide) widen_projection(ref, ref, n, pre);
    for (u32 i = 0; i < slots; i++) {
        if (keep_uv || !ti[i].w) continue;
        for (u32 k = 0; k < n; k++) {
            f32x *uv = i ? ref[k].uv_extra[i - 1u] : ref[k].uv;
            uv[0] /= (f32x)ti[i].w, uv[1] /= (f32x)ti[i].h;
        }
    }
    ID3D11Buffer *none = NULL;
    ID3D11DeviceContext_GSSetShader(c, s_chk[j].gs, NULL, 0);
    ID3D11DeviceContext_SOSetTargets(c, 1, &s_chk_so, &zero);
    ID3D11DeviceContext_IASetPrimitiveTopology(c, D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
    ID3D11DeviceContext_Draw(c, n, 0);
    ID3D11DeviceContext_SOSetTargets(c, 1, &none, &zero);
    ID3D11DeviceContext_GSSetShader(c, NULL, NULL, 0);
    s_draw_pipeline_bound = 0; /* topology and the rest are bound again by the next draw */
    ID3D11DeviceContext_CopyResource(c, (ID3D11Resource *)s_chk_read, (ID3D11Resource *)s_chk_so);
    if (FAILED(ID3D11DeviceContext_Map(c, (ID3D11Resource *)s_chk_read, 0, D3D11_MAP_READ, 0, &m))) return;
    s_chk_draws++;
    for (u32 i = 0; i < n; i++) {
        const float *o = (const float *)((const u8 *)m.pData + (size_t)i * CHK_STRIDE);
        const XbpHv *h = &ref[i];
        u32 gc = chk_byte(o[21]) << 16 | chk_byte(o[22]) << 8 | chk_byte(o[23]) | chk_byte(o[24]) << 24;
        u32 gs = chk_byte(o[25]) << 16 | chk_byte(o[26]) << 8 | chk_byte(o[27]) | chk_byte(o[28]) << 24;
        float e[30];
        memcpy(e, h->p, 16), memcpy(e + 4, h->uv, 8), memcpy(e + 6, h->tex_z, 16);
        memcpy(e + 10, h->uv_extra, 24), memcpy(e + 16, h->tex_q, 16), e[20] = h->point_size;
        s_chk_vertices++;
        if (!memcmp(o, e, 21 * sizeof(float)) && !memcmp(o + 29, &h->fog, sizeof(float)) && gc == h->c && gs == h->specular) continue;
        u32 f = 0;
        while (f < 21u && !memcmp(o + f, e + f, 4)) f++;
        if (++s_chk_bad <= 30u)
            port_log("gvcheck: MISMATCH %s draw, vertex %u/%u, field %u: %08x vs %08x; c %08x vs %08x; spec %08x vs %08x\n",
                     g->fixed ? "fixed" : "program", i, n, f, f < 21u ? ((const u32 *)o)[f] : ((const u32 *)o)[29],
                     f < 21u ? ((const u32 *)e)[f] : *(const u32 *)&h->fog,
                     gc, h->c, gs, h->specular);
        break;
    }
    ID3D11DeviceContext_Unmap(c, (ID3D11Resource *)s_chk_read, 0);
    if (!(s_chk_draws % 20000u))
        port_log("gvcheck: %llu draws, %llu vertices compared, %llu draws differ\n", s_chk_draws, s_chk_vertices, s_chk_bad);
}
