/* One classification per submitted draw, including raw push-buffer vertices and FVF draws
 * that bypass xbp_vsh_draw. Occlusion is orthogonal: both routes feed the same query. */
XbpVertexPath g_xbp_vertex_path;
static struct {
    u64 draws[VP_COUNT], query_cpu, query_gpu, pending_frames;
    u32 last_pending;
} s_paths;

static void gv_count(void)
{
    if (!xbp_gv_on()) return;
    XbpVertexPath path = g_xbp_vertex_path;
    s_paths.draws[path]++;
    if (path == VP_PENDING && (!s_paths.pending_frames || s_paths.last_pending != g_xd.frames)) {
        s_paths.pending_frames++;
        s_paths.last_pending = g_xd.frames;
    }
    if (xbp_query_counting()) {
        if (g_xbp_gv) s_paths.query_gpu++;
        else s_paths.query_cpu++;
    }
}

void xbp_gv_report(void)
{
    const u64 *d = s_paths.draws;
    port_log("d3d: shader cache hits %ld compiles %ld render compiles %ld rejected %ld\n",
             s_hits, s_compiles, s_render_compiles, s_rejected);
    if (!xbp_gv_on()) return;
    port_log("d3d: vertex GPU program %llu fixed %llu fvf %llu; CPU fvf %llu pretransformed %llu push %llu unavailable %llu diagnostics %llu "
             "unsupported %llu point_scale %llu spot %llu indices %llu declaration_limit %llu shader_failed %llu "
             "pending %llu ui %llu span %llu upload %llu; pending frames %llu; query GPU %llu CPU %llu\n",
             d[VP_PROGRAM], d[VP_FIXED], d[VP_FVF_GPU], d[VP_FVF], d[VP_FVF_RHW], d[VP_PUSH], d[VP_UNAVAILABLE], d[VP_DIAGNOSTICS],
             d[VP_UNSUPPORTED], d[VP_POINT_SCALE], d[VP_SPOT], d[VP_INDICES], d[VP_DECL_LIMIT], d[VP_FAILED],
             d[VP_PENDING], d[VP_UI], d[VP_SPAN], d[VP_UPLOAD], s_paths.pending_frames, s_paths.query_gpu, s_paths.query_cpu);
    port_log("d3d: vertex ring copied %llu KiB, reused %llu unwritten spans (%llu KiB)\n", s_gv_copied_bytes >> 10, s_gv_kept,
             s_gv_kept_bytes >> 10);
    if (s_gv_debug)
        port_log("gvcheck: final %llu draws, %llu vertices compared, %llu draws differ\n", s_chk_draws, s_chk_vertices, s_chk_bad);
}
