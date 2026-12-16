/* D3D8 fixed-function declaration path. Positions use row vectors. Transform
 * normals by the inverse transpose so nonuniform world scales keep them perpendicular. */
static f32x dot3(const f32x *a, const f32x *b)
{
    return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}

/* sqrtss is IEEE's correctly rounded root, as sqrtf: the same bits without
 * the library call /fp:strict keeps. */
static f32x unit3(f32x *v)
{
    f32x len = _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(dot3(v, v))));
    if (len > 0.0f)
        for (u32 k = 0; k < 3u; k++) v[k] /= len;
    return len;
}

static void transform3(f32x *o, const f32x *v, const f32x *m, f32x w)
{
    for (u32 k = 0; k < 3u; k++) o[k] = v[0]*m[k] + v[1]*m[k+4] + v[2]*m[k+8] + w*m[k+12];
}

/* D3D8 point scale is in eye space. A pretransformed vertex already
 * supplies pixels, as does a program writing oPts.x. Clamp in gs_points
 * before converting Xbox pixels to internal-resolution pixels. */
f32x xbp_point_size(const f32x *pos, const void *attribute)
{
    f32x size;
    memcpy(&size, attribute ? attribute : &g_xd.point.size, sizeof size);
    if (!attribute && !(size > 0)) size = 1.0f;
    if (pos && g_xd.point.scale == 1u) {
        f32x world[3], eye[3], a, b, c;
        transform3(world, pos, g_xd.xf[6], 1);
        transform3(eye, world, g_xd.xf[0], 1);
        f32x d = sqrtf(dot3(eye, eye));
        memcpy(&a, &g_xd.point.a, sizeof a);
        memcpy(&b, &g_xd.point.b, sizeof b);
        memcpy(&c, &g_xd.point.c, sizeof c);
        f32x denom = a + d * (b + d * c);
        if (denom > 0) size *= g_xd.vp[3] / sqrtf(denom);
    }
    return size;
}

/* What a draw's vertices share, made once per draw by xbp_fixed_prepare by
 * the same operations each vertex used to repeat: the world matrix's
 * cofactors and determinant sign, each enabled light's direction and spot
 * cone cosines. Every vertex therefore keeps its bits. */
static struct {
    f32x cof[3][3];
    int flip;
    f32x dir[8][3], outer[8], inner[8];
} s_fixed;

void xbp_fixed_prepare(void)
{
    const f32x *m = g_xd.xf[6];
    f32x det = 0;
    for (u32 i = 0; i < 3u; i++) {
        u32 j = (i + 1u) % 3u, k = (j + 1u) % 3u;
        f32x cofactor = m[4+j]*m[8+k] - m[4+k]*m[8+j];
        det += m[i] * cofactor;
        s_fixed.cof[i][0] = cofactor;
        s_fixed.cof[i][1] = m[8+j]*m[k] - m[8+k]*m[j];
        s_fixed.cof[i][2] = m[j]*m[4+k] - m[k]*m[4+j];
    }
    s_fixed.flip = det < 0;
    u64 enabled = ((u64)g_xd.lights_high << 32) | g_xd.lights_on;
    for (u32 slot = 0; enabled && slot < 8u; slot++, enabled &= enabled - 1u) {
        unsigned long i;
        _BitScanForward64(&i, enabled);
        const XbpLight *l = xbp_light(i);
        if (l->type == 3u) {
            for (u32 k = 0; k < 3u; k++) s_fixed.dir[slot][k] = -l->direction[k];
            unit3(s_fixed.dir[slot]);
        } else if (l->type == 2u) {
            s_fixed.outer[slot] = cosf(l->phi * 0.5f);
            s_fixed.inner[slot] = cosf(l->theta * 0.5f);
        }
    }
}

static void world_normal(f32x *n, const f32x *normal)
{
    for (u32 i = 0; i < 3u; i++)
        n[i] = normal[0] * s_fixed.cof[i][0] + normal[1] * s_fixed.cof[i][1] + normal[2] * s_fixed.cof[i][2];
    if (s_fixed.flip) for (u32 i = 0; i < 3u; i++) n[i] = -n[i];
    unit3(n);
}

/* D3DMCS_COLOR1 and COLOR2 select the diffuse and specular vertex
 * attributes independently for each term. Missing attributes use material. */
static const f32x *material_color(u32 source, const f32x *material, const f32x *color1, const f32x *color2)
{
    if (g_xd.color_vertex) {
        if (source == 1u && color1) return color1;
        if (source == 2u && color2) return color2;
    }
    return material;
}

static void illuminate(const f32x *pos, const f32x *n, const f32x *color1, const f32x *color2, f32x *out)
{
    const XbpMaterial *mat = &g_xd.material;
    const f32x *diffuse = material_color(g_xd.diffuse_source, mat->diffuse, color1, color2);
    const f32x *ambient = material_color(g_xd.ambient_source, mat->ambient, color1, color2);
    const f32x *emissive = material_color(g_xd.emissive_source, mat->emissive, color1, color2);
    f32x sum[3];
    for (u32 k = 0; k < 3u; k++)
        sum[k] = ambient[k] * ((g_xd.ambient >> (16u - 8u*k)) & 255u) / 255.0f;
    u64 enabled = ((u64)g_xd.lights_high << 32) | g_xd.lights_on;
    for (u32 slot = 0; enabled && slot < 8u; slot++, enabled &= enabled - 1u) {
        unsigned long i;
        _BitScanForward64(&i, enabled);
        const XbpLight *l = xbp_light(i);
        f32x dir[3], atten = 1.0f;
        if (!l->type) continue;
        if (l->type == 3u) {
            memcpy(dir, s_fixed.dir[slot], sizeof dir);
        } else {
            for (u32 k = 0; k < 3u; k++) dir[k] = l->position[k] - pos[k];
            f32x d = unit3(dir);
            if (d > l->range) continue;
            f32x denom = l->attenuation[0] + d * (l->attenuation[1] + d*l->attenuation[2]);
            if (denom > 0) atten = 1.0f / denom;
            if (l->type == 2u) {
                f32x cone = -dot3(dir, l->direction), outer = s_fixed.outer[slot], inner = s_fixed.inner[slot];
                if (cone <= outer) continue;
                if (cone < inner) atten *= powf((cone - outer) / (inner - outer), l->falloff);
            }
        }
        f32x ndl = fmaxf(0, dot3(n, dir));
        for (u32 k = 0; k < 3u; k++)
            sum[k] += atten * (ndl * diffuse[k] * l->diffuse[k] + ambient[k] * l->ambient[k]);
    }
    for (u32 k = 0; k < 3u; k++) out[k] = emissive[k] + sum[k];
    out[3] = diffuse[3];
}

static u32 pack(const f32x *f);

/* Lighting without a normal stream uses a zero normal, as in D3D8: only the
 * emissive and ambient terms remain. Unlit vertex colours would be too bright. */
u32 xbp_fvf_color(const f32x *pos, const u8 *normal, const u8 *diffuse, const u8 *specular)
{
    f32x world[3], n[3] = {0, 0, 0}, local[3], color[4];
    transform3(world, pos, g_xd.xf[6], 1);
    if (normal) {
        memcpy(local, normal, sizeof local);
        world_normal(n, local);
    }
    f32x color1[4], color2[4];
    if (diffuse) xbp_vsh_fetch(0x40u, diffuse, color1);
    if (specular) xbp_vsh_fetch(0x40u, specular, color2);
    illuminate(world, n, diffuse ? color1 : NULL, specular ? color2 : NULL, color);
    return pack(color);
}

/* Both FVF streams and fixed declarations use the same texture coordinate
 * generation. A reflection vector must retain its third component for cubes.
 * A vertex's world and eye positions, world and eye normals and reflection
 * are made once and shared by its stages, by the same operations as before,
 * so every bit is the same. */
typedef struct FixedUvIn {
    const f32x *pos;
    const u8 *normal;
    int have_world, have_eye, have_n, have_view, have_reflect;
    f32x world[3], eye[3], n[3], view[3], reflect[3];
} FixedUvIn;

static void fixed_uv(f32x *uv, u32 stage, FixedUvIn *in)
{
    u32 mode = g_xd.tss[stage][XBP_TSS_TEXCOORD] >> 16;
    if (mode == 4u) {
        memcpy(uv, in->pos, 12);
        uv[3] = 1;
    } else if (mode == 2u || ((mode == 1u || mode == 3u) && in->normal)) {
        if (!in->have_world) transform3(in->world, in->pos, g_xd.xf[6], 1), in->have_world = 1;
        if (!in->have_eye) transform3(in->eye, in->world, g_xd.xf[0], 1), in->have_eye = 1;
        if (mode == 2u) memcpy(uv, in->eye, 12);
        else {
            if (!in->have_n) {
                f32x local[3];
                memcpy(local, in->normal, 12);
                world_normal(in->n, local);
                in->have_n = 1;
            }
            if (!in->have_view) {
                transform3(in->view, in->n, g_xd.xf[0], 0);
                unit3(in->view);
                in->have_view = 1;
            }
            if (mode == 1u) memcpy(uv, in->view, 12);
            else {
                if (!in->have_reflect) {
                    f32x eye[3];
                    memcpy(eye, in->eye, sizeof eye);
                    unit3(eye);
                    f32x scale = 2.0f * dot3(eye, in->view);
                    for (u32 k = 0; k < 3u; k++) in->reflect[k] = eye[k] - scale * in->view[k];
                    in->have_reflect = 1;
                }
                memcpy(uv, in->reflect, 12);
            }
        }
        uv[3] = 1;
    }
    if (g_xd.tss[stage][21] & 0xFu) {
        f32x tin[4];
        memcpy(tin, uv, sizeof tin);
        transform3(uv, tin, g_xd.xf[stage + 2u], tin[3]);
    }
}

void xbp_fixed_uv(f32x *uv, u32 stage, const f32x *pos, const u8 *normal)
{
    FixedUvIn in = {pos, normal, 0, 0, 0, 0, 0, {0}, {0}, {0}, {0}, {0}};
    fixed_uv(uv, stage, &in);
}

static void fixed_vertex(const XbpVsh *decl, f32x v[16][4], f32x out[13][4])
{
    const f32x *color1 = decl->in[3].used ? v[3] : NULL;
    const f32x *color2 = decl->in[4].used ? v[4] : NULL;
    FixedUvIn in = {v[0], decl->in[2].used ? (const u8 *)v[2] : NULL, 0, 0, 0, 0, 0, {0}, {0}, {0}, {0}, {0}};
    int normal = decl->in[2].used;
    memcpy(out[3], color1 ? color1 : g_xd.material.diffuse, 16);
    memcpy(out[4], v[4], 16);
    if (normal) {
        transform3(in.world, v[0], g_xd.xf[6], 1);
        world_normal(in.n, v[2]);
        in.have_world = in.have_n = 1;
    }
    /* Without a normal D3D lights with a zero one (emissive and ambient). An unknown lighting state (legacy
     * captures) still requires a normal. */
    if (g_xd.lighting == 1u || (!g_xd.lighting && normal && (g_xd.lights_on || g_xd.lights_high))) {
        if (!in.have_world) transform3(in.world, v[0], g_xd.xf[6], 1), in.have_world = 1;
        illuminate(in.world, in.n, color1, color2, out[3]);
    }
    for (u32 s = 0; s < 4; s++) {
        u32 coord = g_xd.tss[s][XBP_TSS_TEXCOORD], mode = coord >> 16;
        f32x *uv = out[9u + s];
        if (!mode) memcpy(uv, v[9u + (coord & 3u)], 16);
        if (mode || g_xd.tss[s][21])
            fixed_uv(uv, s, &in);
    }
}
