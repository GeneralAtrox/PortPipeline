/* The converted vertex shaders are already compiled into each title. Keep their
 * bytecode (and input layouts) intact. A small pass-through stage per output
 * signature scales clip coordinates before clipping. Shrinking a D3D viewport
 * alone would still discard the triangles beyond the original frustum. */
typedef struct ProjectionShader {
    struct ProjectionShader *next;
    ID3D11GeometryShader *shader;
    size_t length;
    const char *signature;
    unsigned prim;
} ProjectionShader;

static ID3D11GeometryShader *projection_shader(const XbShader *vs, unsigned prim)
{
    static ProjectionShader *cache;
    const char *signature = strstr(vs->hlsl, "struct VSOut");
    const char *end = signature ? strstr(signature, "};") : NULL;
    if (!end) return NULL;
    size_t length = (size_t)(end + 2 - signature);
    for (ProjectionShader *p = cache; p; p = p->next)
        if (p->prim == prim && p->length == length && !memcmp(signature, p->signature, length)) return p->shader;

    unsigned n = prim == 1 ? 1 : prim == 3 ? 2 : 3;
    char source[4096];
    if (length > sizeof source - 512) return NULL;
    sprintf_s(source, sizeof source,
              "%.*s\ncbuffer Scene : register(b0) { float2 scale; };\n"
              "[maxvertexcount(%u)] void main(%s VSOut v[%u], inout %sStream<VSOut> outp) {\n"
              " [unroll] for (uint i=0; i<%u; ++i) { VSOut o=v[i]; o.pos.xy *= scale; outp.Append(o); }\n}",
              (int)length, signature, n, n == 1 ? "point" : n == 2 ? "line" : "triangle", n,
              n == 1 ? "Point" : n == 2 ? "Line" : "Triangle", n);
    ID3DBlob *code = compile(source, "gs_5_0", "scene projection");
    ProjectionShader *p = (ProjectionShader *)calloc(1, sizeof *p);
    if (!p) xb_stop("d3d_host", "no memory for scene projection", 0);
    HRESULT hr = ID3D11Device_CreateGeometryShader(s_dev, ID3D10Blob_GetBufferPointer(code),
                                                   ID3D10Blob_GetBufferSize(code), NULL, &p->shader);
    ID3D10Blob_Release(code);
    if (FAILED(hr)) gpu_fail("scene projection", hr);
    p->signature = signature;
    p->length = length;
    p->prim = prim;
    p->next = cache;
    cache = p;
    return p->shader;
}

/* An oversized surface may hold a flat backdrop or a supersampled camera.
 * Allow for tile padding when comparing it to the guest frame. */
static int separate_layer(float width, float height)
{
    return (width > 1.05f || height > 1.05f) && fabsf(width - height) > 0.05f;
}

/* Test the whole draw, not individual triangles. A fade can be a tessellated,
 * double-sided plane. Moving just the triangles touching an edge opens seams. */
typedef struct {
    const float *rows;
    const u32 *indices;
    unsigned count, nrows;
} ProjectionInput;

typedef struct { float left, top, right, bottom; } BackdropRect;

/* Each pair of triangles must share a diagonal and cover opposite halves
 * of a rectangle. The rectangle list GS supplies the missing fourth corner. */
static int fill_cell(const float *v[6], unsigned prim, BackdropRect *cell)
{
    unsigned corners[2] = {0};
    cell->left = cell->right = v[0][0];
    cell->top = cell->bottom = v[0][1];
    for (unsigned i = 1; i < 3; ++i) {
        cell->left = fminf(cell->left, v[i][0]);
        cell->right = fmaxf(cell->right, v[i][0]);
        cell->top = fminf(cell->top, v[i][1]);
        cell->bottom = fmaxf(cell->bottom, v[i][1]);
    }
    if (cell->left == cell->right || cell->top == cell->bottom) return 0;
    for (unsigned i = 0; i < (prim == 8 ? 3u : 6u); ++i) {
        const float *p = v[prim == 6 && i >= 3 ? i - 2 : i];
        if ((p[0] != cell->left && p[0] != cell->right) || (p[1] != cell->top && p[1] != cell->bottom)) return 0;
        unsigned bit = 1u << ((p[0] == cell->right) + 2 * (p[1] == cell->bottom));
        if (corners[i / 3] & bit) return 0;
        corners[i / 3] |= bit;
    }
    unsigned shared = corners[0] & corners[1];
    return prim == 8 || shared == 6 || shared == 9;
}

/* Axis-aligned orthographic projection from a screen corner, with W fixed. */
static int screen_ortho(const float *p)
{
    return p[0] && !p[1] && !p[2] && fabsf(p[3]) == 1 &&
           !p[4] && p[5] && !p[6] && fabsf(p[7]) == 1 &&
           !p[8] && !p[9] && p[10] &&
           !p[12] && !p[13] && !p[14] && p[15] == 1;
}

static int fill_covers_view(const XbShader *vs, BackdropRect box, float z)
{
    /* With viewport transforms disabled, positions are guest pixel centres. */
    if (!xb_rs(304))
        return box.left <= 0 && box.top <= 0 && box.right >= s_vp.w - 0.5f && box.bottom >= s_vp.h - 0.5f;

    /* Only inspect constant groups read by the vertex shader. */
    if (!vs->cgrp_ok || vs->cgrp == ~(u64)0) return 0;
    if (!(vs->cgrp & 1u))
        return box.left == -1 && box.right == 1 && box.top == -1 && box.bottom == 1;
    const float *m = s_const[0], *p = m + 48;
    /* Kameo brackets its fitted movie with a 640x480 matte and a 1280x720
     * fade. Both span clip space using just c0..3. Test the transformed
     * bounds so partial panels using the same shader stay fitted. */
    if (vs->cgrp == 1 && screen_ortho(m)) {
        float x0 = box.left * m[0] + m[3], x1 = box.right * m[0] + m[3];
        float y0 = box.top * m[5] + m[7], y1 = box.bottom * m[5] + m[7];
        return fminf(x0, x1) <= -1 && fmaxf(x0, x1) >= 1 &&
               fminf(y0, y1) <= -1 && fmaxf(y0, y1) >= 1;
    }
    /* Too Human's plane has object rows c0..3 and view-projection c12..15. */
    if (!(vs->cgrp & 8u) || m[1] || m[2] || m[3] || m[4] || m[6] || m[7] || m[11] || m[15] != 1 ||
        p[1] || p[2] || p[3] || p[4] || p[6] || p[7] || p[11] != 1) return 0;
    float depth = z * m[10] + m[14], w = depth + p[15];
    float tx = (z * m[8] + m[12]) * p[0] + depth * p[8] + p[12];
    float ty = (z * m[9] + m[13]) * p[5] + depth * p[9] + p[13];
    float sx = m[0] * p[0], sy = m[5] * p[5];
    return w > 0 && box.left * sx + tx <= -w && box.right * sx + tx >= w &&
           box.top * sy + ty <= -w && box.bottom * sy + ty >= w;
}

static int backdrop_fill(unsigned prim, const XbShader *vs, const XbShader *ps, const ProjectionInput *in)
{
    if (!in || !in->rows || !vs->n_inputs || !ps || ps->pixel_texture16 || vs->vertex_texture) return 0;
    unsigned step = prim == 8 ? 3 : prim == 6 ? 4 : 6;
    if (prim == 4) {
        if (!in->count || in->count % step || in->count / step > 16) return 0;
    } else if ((prim != 6 && prim != 8) || in->count != step) return 0;
    if (s_vp.x || s_vp.y || s_vp.w != s_game_w || s_vp.h != s_game_h) return 0;
    if (s_scissor_set && xb_rs(200) && (s_scissor.left > 0 || s_scissor.top > 0 ||
        s_scissor.right < (LONG)s_game_w || s_scissor.bottom < (LONG)s_game_h)) return 0;
    /* A single texel can tint a fade. Keep artwork and glyph atlases fitted. */
    for (unsigned i = 0; i < 16; ++i) {
        XbHostTex *t = s_tex[i];
        if (t && (t->w != 1 || t->h != 1 || t->cube || t->vol)) return 0;
    }

    /* Count coincident front and back faces once. Reject overlaps and holes
     * so a frame or several unrelated HUD panels cannot pass on bounds alone. */
    BackdropRect cells[16], box = {0};
    unsigned count = 0;
    float z = 0;
    double area = 0;
    for (unsigned i = 0; i < in->count; i += step) {
        const float *v[6];
        for (unsigned j = 0; j < step; ++j) {
            unsigned row = in->indices ? in->indices[i+j] : i+j;
            if (row >= in->nrows) return 0;
            v[j] = in->rows + (size_t)row * vs->n_inputs * 4;
            if (!i && !j) z = v[j][2];
            if (v[j][2] != z || v[j][3] != 1 || !isfinite(v[j][0]) || !isfinite(v[j][1])) return 0;
        }
        BackdropRect cell;
        if (!fill_cell(v, prim, &cell)) return 0;
        unsigned k;
        for (k = 0; k < count; ++k) {
            BackdropRect c = cells[k];
            if (cell.left == c.left && cell.right == c.right && cell.top == c.top && cell.bottom == c.bottom) break;
            if (cell.left < c.right && cell.right > c.left && cell.top < c.bottom && cell.bottom > c.top) return 0;
        }
        if (k != count) continue;
        if (!count) box = cell;
        cells[count++] = cell;
        box.left = fminf(box.left, cell.left);
        box.right = fmaxf(box.right, cell.right);
        box.top = fminf(box.top, cell.top);
        box.bottom = fmaxf(box.bottom, cell.bottom);
        area += ((double)cell.right - cell.left) * ((double)cell.bottom - cell.top);
    }
    return area == ((double)box.right - box.left) * ((double)box.bottom - box.top) && fill_covers_view(vs, box, z);
}

#ifdef XB_D3D_STATES_3529
/* The 3529 renderer leaves the write bit set with depth testing disabled.
 * Its colour and bloom composites use a single triangle twice the viewport
 * size. Scaling its clip X a second time clamps the right side to one texel.
 * Menu blur reads a quarter-size resolve, so check the surface type and
 * all three projected corners instead of the texture dimensions. The same
 * shader also draws world geometry. */
static int resolved_triangle(const XbShader *vs, const ProjectionInput *in)
{
    if (in->count != 3 || !vs->cgrp_ok || vs->cgrp != 1 || !screen_ortho(s_const[0]) ||
        !s_tex[0] || !s_tex[0]->rtv || s_const[0][3] != -1 || s_const[0][7] != 1) return 0;
    unsigned corners = 0;
    for (unsigned i = 0; i < 3; ++i) {
        unsigned row = in->indices ? in->indices[i] : i;
        if (row >= in->nrows) return 0;
        const float *v = in->rows + (size_t)row * vs->n_inputs * 4;
        float x = v[0] * s_const[0][0], y = v[1] * s_const[0][5];
        if (v[3] != 1) return 0;
        if (!x && !y) corners |= 1;
        if (x == 4 && !y) corners |= 2;
        if (!x && y == -4) corners |= 4;
    }
    return corners == 7;
}

/* The full-screen movie is a luma plane and two half-size chroma
 * planes (guest format 2, 8-bit) over a live scene. Keep the crossfade
 * inside the movie and clear the uncovered sides. */
static int movie_layer(const XbShader *vs, const ProjectionInput *in, float ratio)
{
    if (in->count != 6 || vs->n_inputs != 2 || !s_target[0] || !s_target[0]->rtv ||
        s_target[0]->w != s_tgt_w || s_target[0]->h != s_tgt_h) return 0;
    for (unsigned i = 0; i < 3; ++i) {
        XbHostTex *p = s_tex[i];
        unsigned scale = i ? 2 : 1;
        if (!p || p->rtv || (xb_slot_fetch[i][0] & 63u) != 2u || p->w * scale != s_game_w || p->h * scale != s_game_h) return 0;
    }
    if (ratio < 1) s_hud_x = ratio;
    else s_hud_y = 1 / ratio;
    s_movie_half_pixel = 1;
    LONG w = (LONG)s_tgt_w, h = (LONG)s_tgt_h;
    LONG x = (LONG)roundf((float)w * (1 - s_hud_x) * 0.5f);
    LONG y = (LONG)roundf((float)h * (1 - s_hud_y) * 0.5f);
    if (!x && !y) return 1;
    D3D11_RECT bars[2] = {{0, 0, x ? x : w, y ? y : h}, {x ? w - x : 0, y ? h - y : 0, w, h}};
    const float black[4] = {0, 0, 0, 1};
    ID3D11DeviceContext1 *ctx;
    if (SUCCEEDED(ID3D11DeviceContext_QueryInterface(s_ctx, &IID_ID3D11DeviceContext1, (void **)&ctx))) {
        ID3D11DeviceContext1_ClearView(ctx, (ID3D11View *)s_target[0]->rtv, black, bars, 2);
        ID3D11DeviceContext1_Release(ctx);
    }
    return 1;
}

/* Sprites have XY in the second and third components and a screen matrix
 * after four object rows. Only the full-size background and its border
 * span the output. Keep the animated foreground, glyphs and HUD together
 * at their original aspect, including on taller displays. The loading
 * card is drawn with both 8734 and 8736, depending on the previous pass. */
static int sprite_layer(const XbShader *vs, const ProjectionInput *in, float ratio)
{
    const float *m = s_const[0];
    if (!vs->cgrp_ok || !xb_rs(60) || !s_tex[0] || s_tex[0]->rtv) return 0;
    int sprite = vs->cgrp == 7 && vs->n_inputs == 1 && screen_ortho(m + 16);
    int glyph = vs->cgrp == 3 && vs->n_inputs == 3 && m[0] == 2.f / s_game_w && m[1] == 2.f / s_game_h;
    if (!sprite && !glyph) return 0;
    if (sprite && in->count == 6 && s_tex[0]->w == s_game_w && s_tex[0]->h == s_game_h &&
        m[0] == 1 && !m[1] && !m[4] && m[5] == 1 && fabsf(m[3]) <= 1 && fabsf(m[7]) <= 1) {
        const float *v[6];
        for (unsigned i = 0; i < 6; ++i) {
            unsigned row = in->indices ? in->indices[i] : i;
            if (row >= in->nrows) return 0;
            v[i] = in->rows + (size_t)row * 4 + 1;
        }
        BackdropRect rect;
        if (fill_cell(v, 4, &rect) && !rect.left && !rect.top &&
            rect.right == s_game_w && rect.bottom == s_game_h) {
            /* The sprite shader subtracts half a guest pixel before the
             * screen transform. Give each edge a texel of overscan plus
             * any border offset so the last row and column are covered. */
            s_hud_x = 1 + 2 * (1 + fabsf(m[3])) / s_game_w;
            s_hud_y = 1 + 2 * (1 + fabsf(m[7])) / s_game_h;
            return 1;
        }
    }
    if (ratio < 1) s_hud_x = ratio;
    else s_hud_y = 1 / ratio;
    return 1;
}
#endif

#include "xb_gpu_matte.h"

/* A HUD mesh can leave Z enabled with ALWAYS and no writes. Check for a
 * screen-space orthographic projection after the three model rows (c3..6):
 * the origin maps to a clip corner and W stays one. Kameo's book uses a
 * perspective matrix here, and its full-screen background really tests Z. */
static int orthographic_overlay(void)
{
    if (depth_word_on() ? (s_dc & 0x74u) != 0x70u : xb_rs(44) != 7 || xb_rs(48)) return 0;
#if defined(XB_D3D_STATES_2417) && XB_D3D_STATES_2417 == 0x82755130u
    /* Kameo's scissored text projects glyphs directly from c0..3.
     * ALWAYS with no Z writes must fit like the depth-disabled batch. */
    if (s_vs_addr == 0x8206d568u && xb_rs(200) && screen_ortho(s_const[0])) return 1;
#endif
    return screen_ortho(s_const[0] + 12);
}

static ID3D11GeometryShader *scene_projection(unsigned prim, const XbShader *ps, const ProjectionInput *in)
{
    static ID3D11Buffer *cb;
    static float previous;
    static unsigned scene_frame;
    static float scene_w, scene_h;
    static int logged;
    s_scene_x = 1.0f;
    if (!xb_display.aspect || !g_gfx.frame_h || !g_gfx.frame_w || !s_game_h || !s_game_w) return NULL;
#ifdef XB_COMPOSITE_ASPECT
    /* The presentation pass fits the entire composite. Scaling individual
     * layers here would misalign their depth, post-processing and HUD. */
    float ratio = 1.0f;
#else
    float ratio = ((float)s_game_w / s_game_h) / ((float)g_gfx.frame_w / g_gfx.frame_h);
#endif
    if (fabsf(ratio - 1) < 0.0001f) return NULL;
    /* Leave shadow maps, cube faces, downsample and lookup passes alone. */
    if (s_vp.w < s_game_w * 0.95f || s_vp.h < s_game_h * 0.95f || s_vp.w == s_vp.h) return NULL;
#ifdef XB_FIT_SPRITE_VS
    /* PQ2 renders its title and text as a single 1280x720 sprite layer. Keep every quad on the same
     * fitted viewport so a full-screen background cannot zoom independently on a taller display. */
    if (s_vs_addr == XB_FIT_SPRITE_VS && !s_vp.x && !s_vp.y && s_vp.w == s_game_w && s_vp.h == s_game_h) {
        if (ratio < 1) s_hud_x = ratio;
        else s_hud_y = 1 / ratio;
        return NULL;
    }
#endif
    /* Soulcalibur IV's versus outline samples a blurred copy of the
     * already projected depth. Expanding that quad projects it twice. */
    if (s_vs_addr == 0xfbe555c4u && s_ps_addr == 0xfbe9532au &&
        s_tex[0] && s_tex[0]->rtv && prim == 4) return NULL;
    int oversized = separate_layer(s_vp.w / s_game_w, s_vp.h / s_game_h);
    const XbShader *vs = xb_shader_find(s_vs_addr);
    if (!vs || vs->memexport || !vs->hlsl) return NULL;
#ifdef XB_D3D_STATES_3529
    if (prim == 4 && in && in->rows && vs->n_inputs && !s_vp.x && !s_vp.y &&
        s_vp.w == s_game_w && s_vp.h == s_game_h && xb_rs(304) &&
        (sprite_layer(vs, in, ratio) || movie_layer(vs, in, ratio) ||
         (depth_word_on() && !(s_dc & 2u) && resolved_triangle(vs, in)))) return NULL;
#endif
    /* A material can disable the comparison while retaining depth writes
     * and the same camera. Fitting that batch to the HUD viewport cuts its
     * geometry at both safe-area edges. Require a bound depth surface for
     * this case since flat passes can inherit the write bit. */
    int depth = depth_word_on() ? (s_dc & 2u) || (s_depth && (s_dc & 4u))
                                : xb_rs(40) || (s_depth && xb_rs(48));
    /* A sky dome can be the first opaque geometry with depth disabled.
     * Recognise a perspective transform in the first four constant rows:
     * Z and W have parallel spatial axes, with different translations. */
    const float *z = s_const[0] + 8, *w = z + 4;
    float zz = z[0]*z[0] + z[1]*z[1] + z[2]*z[2];
    float ww = w[0]*w[0] + w[1]*w[1] + w[2]*w[2];
    float zw = z[0]*w[0] + z[1]*w[1] + z[2]*w[2];
    int perspective = !xb_rs(60) && ww > 0.0001f && zz > 0.0001f &&
                      zw*zw > 0.9999f * zz*ww && fabsf(z[3] - w[3]) > 0.0001f;
    if (prim == 8 || !xb_rs(304) || (!perspective && (!depth || orthographic_overlay()))) {
        /* Flat art in an oversized layer is fitted once, at composition. */
        if (oversized) return NULL;
        /* Resolved scene quads already contain the wider view. Other flat
         * draws (including movies and the HUD) fit in the native safe area. */
        for (unsigned i = 0; i < 16; i++) {
            XbHostTex *t = s_tex[i];
            if (!t || !t->rtv || t->w < s_tgt_w / 4 || t->h < s_tgt_h / 4) continue;
            if (separate_layer((float)t->w / s_tgt_w, (float)t->h / s_tgt_h) &&
                !(scene_frame == s_frames && fabsf(t->w - scene_w) < 1 && fabsf(t->h - scene_h) < 1)) break;
            return NULL;
        }
        if (cinematic_matte(prim, vs, in, ratio)) return NULL;
        if (backdrop_fill(prim, vs, ps, in)) return NULL;
        if (ratio < 1) s_hud_x = ratio;
        else s_hud_y = 1 / ratio;
        return NULL;
    }

    /* For a narrower display, expanding a full-width viewport clips only
     * outside the target. This avoids a geometry shader for every triangle.
     * Wider views still need pre-clip scaling to reveal extra geometry. */
    XbHostTex *target = s_target[0] ? s_target[0] : s_depth;
    if (ratio > 1 && ratio <= 2 && !s_vp.x && s_vp.w == s_game_w && target &&
        target->w == s_tgt_w && s_tgt_w * ratio < D3D11_VIEWPORT_BOUNDS_MAX) {
        s_view_x = s_scene_x = ratio;
        return NULL;
    }
    ID3D11GeometryShader *gs = projection_shader(vs, prim == 1 || prim == 3 ? prim : 4);
    if (!gs) return NULL;
    s_scene_x = ratio;
    /* Soulcalibur IV renders the stage at 1360x960, resolves it and
     * composites it with quarter-size bloom before drawing the 1280x720 HUD.
     * Both history and current colour can be sampled. Match their extent
     * to this frame's projected viewport, independent of sampler order. */
    if (oversized) {
        scene_frame = s_frames;
        scene_w = s_vp.w * s_scale;
        scene_h = s_vp.h * s_scale_y;
    }
    if (!cb) {
        D3D11_BUFFER_DESC d = {0};
        d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        d.ByteWidth = 16;
        HRESULT hr = ID3D11Device_CreateBuffer(s_dev, &d, NULL, &cb);
        if (FAILED(hr)) gpu_fail("projection constants", hr);
    }
    if (previous != ratio) {
        float k[4] = {ratio, 1, 0, 0};
        ID3D11DeviceContext_UpdateSubresource(s_ctx, (ID3D11Resource *)cb, 0, NULL, k, 0, 0);
        previous = ratio;
        if (!logged++) port_log("display: scene clip X %.6f, frame %ux%u\n", (double)ratio, g_gfx.frame_w, g_gfx.frame_h);
    }
    ID3D11DeviceContext_GSSetConstantBuffers(s_ctx, 0, 1, &cb);
    return gs;
}
