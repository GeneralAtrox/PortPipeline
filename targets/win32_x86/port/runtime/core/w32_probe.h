/* Compiled with w32_history.c. The draws a click on the paused picture finds. */
static void probe_history(void)
{
    /* A frame with no covered pixels is insufficient evidence of a pick.
     * Name each top draw once, so the scene and the HUD can be told apart. */
    u32 seen[192],n=0;
    for (int y=1;y<12;++y) for (int x=1;x<16;++x) {
        ScrubHitStack hit;
        int px=x*(int)g_gfx.frame_w/16,py=y*(int)g_gfx.frame_h/12;
        if (!scrub_pick_probe(px,py,&hit) || !hit.count) continue;
        u32 id=hit.layer[0].draw_id,k=0;
        const ScrubDrawInfo *d=scrub_pick_draw_info(id);
        if (!d || !d->guest_pc || !d->pixel_count) continue;
        while (k<n && seen[k]!=id) ++k;
        if (k<n) continue;
        seen[n++]=id;
        fprintf(stderr,"route pixel=%d,%d draw=%u guest=%08x layers=%u\n",
                px,py,id,d->guest_pc,(u32)hit.count);
        fprintf(stderr,"route draw=%u pass=%d triangles=%u pixels=%u depth=%s\n",
                id,d->pass_type,d->tri_count,d->pixel_count,d->depth);
    }
    if (!n) w_fail("no historical pixel attribution",w_frames);
}
