/* Measurement only (XBP_VSTAT=1): what the CPU vertex path draws, by path, logged every 600 frames. */
static int s_vstat = -1;
static struct {
    u64 d[4], v[4], i[4]; /* 0 fixed declaration, 1 program batched, 2 program scalar, 3 FVF */
    u64 lit, lights, point_lights, spot, texgen, texxf, fog[8], cvtx, a0, ilu_hi, vp_std, pscale;
    u32 last, handles[64], nh;
} s_vs;
static void vstat(const XbpVsh *s, u32 path, u32 verts, u32 idx)
{
    if (s_vstat < 0) s_vstat = GetEnvironmentVariableA("XBP_VSTAT", NULL, 0) != 0;
    if (!s_vstat) return;
    s_vs.d[path]++, s_vs.v[path] += verts, s_vs.i[path] += idx;
    if (path == 0 || path == 3) {
        u32 n = 0;
        if (g_xd.lighting == 1u || (!g_xd.lighting && s && s->in[2].used && (g_xd.lights_on || g_xd.lights_high))) {
            s_vs.lit++;
            u64 en = ((u64)g_xd.lights_high << 32) | g_xd.lights_on;
            for (; en; en &= en - 1u) {
                unsigned long b;
                _BitScanForward64(&b, en);
                const XbpLight *l = xbp_light(b);
                n++;
                if (l->type == 1u) s_vs.point_lights++;
                if (l->type == 2u) s_vs.spot++;
            }
            s_vs.lights += n;
        }
        for (u32 t = 0; t < 4u; t++) {
            if (g_xd.tss[t][XBP_TSS_TEXCOORD] >> 16) s_vs.texgen++;
            if (g_xd.tss[t][21]) s_vs.texxf++;
        }
        s_vs.fog[g_xd.fog.enable ? (g_xd.fog.gen & 7u) : 7u]++;
        s_vs.cvtx += g_xd.color_vertex != 0;
        s_vs.pscale += g_xd.point.scale == 1u;
    } else if (s) {
        u32 known = 0;
        for (u32 k = 0; k < s_vs.nh; k++) known |= s_vs.handles[k] == g_xd.vshader;
        if (!known && s_vs.nh < 64u) s_vs.handles[s_vs.nh++] = g_xd.vshader;
        for (u32 k = 0; k < s->n; k++) {
            const u32 *ins = s->code[k];
            if (F(3, 1, 1)) { s_vs.a0++; break; }
        }
        for (u32 k = 0; k < s->n; k++) {
            const u32 *ins = s->code[k];
            if (F(1, 25, 3) > 4u) { s_vs.ilu_hi++; break; }
        }
        s_vs.vp_std += s->std && !(g_xd.constant_mode & 0x10u);
    }
    if (g_xd.frames >= s_vs.last + 600u) {
        s_vs.last = g_xd.frames - g_xd.frames % 600u;
        port_log("vstat f=%u fixed %llu/%llu/%llu batch %llu/%llu/%llu scalar %llu/%llu/%llu fvf %llu/%llu/%llu lit %llu lights %llu"
                 " point %llu spot %llu texgen %llu texxf %llu fog %llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu cvtx %llu pscale %llu"
                 " a0 %llu ilu_hi %llu vpstd %llu programs %u\n", g_xd.frames,
                 s_vs.d[0], s_vs.v[0], s_vs.i[0], s_vs.d[1], s_vs.v[1], s_vs.i[1], s_vs.d[2], s_vs.v[2], s_vs.i[2],
                 s_vs.d[3], s_vs.v[3], s_vs.i[3], s_vs.lit, s_vs.lights, s_vs.point_lights, s_vs.spot, s_vs.texgen, s_vs.texxf,
                 s_vs.fog[0], s_vs.fog[1], s_vs.fog[2], s_vs.fog[3], s_vs.fog[4], s_vs.fog[5], s_vs.fog[6], s_vs.fog[7],
                 s_vs.cvtx, s_vs.pscale, s_vs.a0, s_vs.ilu_hi, s_vs.vp_std, s_vs.nh);
    }
}
