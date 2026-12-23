/* xb_d3d.c, its draw diagnostics: the scene marker (XB_MARK) and XB_DIAG_VTX (one translation unit with it; here for the 400-line cap) */
static unsigned s_mark_at, s_mark_last, s_mark_n;
unsigned xb_mark_frame(void) { return s_mark_n ? s_mark_at : ~0u; }
static void mark_draw(void)
{
    static int got;
    static u32 key;
    if (!got) {
        const char *e = getenv("XB_MARK");
        got = 1;
#ifdef XB_MARK_PS
        key = XB_MARK_PS;
#endif
        if (e) key = (u32)strtoul(e, 0, 16);
    }
    if (!key || s_ps_container != key) return;
    if (!s_mark_n || s_frame > s_mark_last + 30) {
        s_mark_at = s_frame, s_mark_n++;
        if (s_mark_n <= 50) port_log("scene marker %u: pixel shader %08x drawn from frame %u\n", s_mark_n, key, s_frame);
    }
    s_mark_last = s_frame;
}

/* XB_DIAG_VTX=<pixel shader key> (bring-up): the first 6 draws with that pixel shader log their vertices as converted, every input, up to 8 vertices,
 * and the guest words they came from (Too Human's post pass fea9caac, P1) */
static void diag_vtx(unsigned prim, unsigned n, unsigned nat, u32 p, u32 stride, const float *v)
{
    static int on = -1, said;
    static u32 diag_key;
    if (on < 0) { const char *e = getenv("XB_DIAG_VTX"); on = e && *e; diag_key = on ? (u32)strtoul(e, 0, 16) : 0; }
    if (on && s_ps_container == diag_key && said < 6) {
        unsigned q, a;
        said++;
        port_log("diag vtx frame %u: vs %08x ps %08x prim %u, %u vertices, stride %u, %u inputs, from %08x:", s_frame, s_vs_container, s_ps_container, prim, n, stride, nat, p);
        for (q = 0; q < n && q < 8; q++) {
            port_log(" |");
            for (a = 0; a < nat; a++) port_log(" (%g %g %g %g)", v[(q * nat + a) * 4], v[(q * nat + a) * 4 + 1], v[(q * nat + a) * 4 + 2], v[(q * nat + a) * 4 + 3]);
        }
        port_log("\n   guest words:");
        for (q = 0; p && stride && q < (n < 3 ? n : 3) * stride / 4 && q < 24; q++) port_log(" %08x", rd32(p + 4 * q));
        port_log("\n");
    }
}
