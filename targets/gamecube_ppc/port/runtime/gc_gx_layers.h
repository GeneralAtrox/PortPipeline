/* Private registration and lifetime of display callbacks, included by gc_gx_display.c. */
GxSceneFn gx_scene_hook;
GxEditFn gx_scene_edit;
static GxDrawNeedCpuFn skip_filter;
static struct SceneLayer { u32 owner; GxSceneFn select; GxDrawNeedCpuFn filter; void *ctx; } layers[8];
static unsigned layer_count, unfiltered_layers;

/* Each primitive belongs to at most one replacement. An unrelated layer
 * returning the empty pass leaves it available to subsequent selectors. */
static GxScenePass select_layer(u64 key, const GxVtx *v, u32 n)
{
    GxScenePass pass = {0};
    for (unsigned i = 0; i < layer_count; ++i) {
        pass = layers[i].select(key, v, n);
        if (pass.insert || pass.edit || pass.skip) break;
    }
    return pass;
}

int gx_scene_add(u32 owner, GxSceneFn select)
{
    return gx_scene_add_ex(owner, select, NULL, NULL);
}

int gx_scene_add_ex(u32 owner, GxSceneFn select, GxDrawNeedCpuFn filter, void *ctx)
{
    if (!owner || !select || layer_count == _countof(layers)) return 0;
    for (unsigned i = 0; i < layer_count; ++i)
        if (layers[i].owner == owner || layers[i].select == select) return 0;
    struct SceneLayer layer = {owner, select, filter, ctx};
    layers[layer_count++] = layer;
    if (!filter) ++unfiltered_layers;
    gx_scene_hook = select_layer;
    return 1;
}

int gx_hooks_need_cpu(u32 prim, u32 count, u64 key)
{
    if (gx_draw_skip_hook && (!skip_filter || skip_filter(prim, count, key, skip_ctx))) return 1;
    for (unsigned i = 0; i < layer_count; ++i)
        if (!layers[i].filter || layers[i].filter(prim, count, key, layers[i].ctx)) return 1;
    return 0;
}

int gx_span_add(u32 owner, GxSpanFn span)
{
    if (!owner || !span || span_draw) return 0;
    span_draw = span;
    span_owner = owner;
    return 1;
}

int gx_projection_add(u32 owner, GxProjectionFn fn, GxSpanFn span)
{
    if (!owner || !fn || gx_proj_hook || (span && !gx_span_add(owner, span))) return 0;
    gx_proj_hook = fn;
    proj_owner = owner;
    return 1;
}

int gx_overlay_register(u32 owner, GxOverlayDrawFn fn, GxDrawSkipFn skip, void *ctx)
{
    return gx_overlay_register_ex(owner, fn, skip, ctx, NULL);
}

int gx_overlay_register_ex(u32 owner, GxOverlayDrawFn fn, GxDrawSkipFn skip, void *ctx, GxDrawNeedCpuFn filter)
{
    if (filter && !skip) return 0;
    if (!owner || !fn || gx_overlay_count == _countof(overlays) || (skip && gx_draw_skip_hook)) return 0;
    for (unsigned i = 0; i < gx_overlay_count; i++)
        if (overlays[i].owner == owner) return 0;
    Overlay o = {owner, fn, ctx};
    overlays[gx_overlay_count++] = o;
    if (skip) gx_draw_skip_hook = skip, skip_ctx = ctx, skip_owner = owner, skip_filter = filter;
    return 1;
}

static void simple_draw(ID3D11Device *dev, ID3D11DeviceContext *c, ID3D11RenderTargetView *rt, const u32 r[4], void *ctx)
{
    (void)ctx;
    gx_overlay_hook(dev, c, rt, r);
}

int gx_overlay_add(u32 owner, GxOverlayFn fn)
{
    if (!fn || gx_overlay_hook || !gx_overlay_register(owner, simple_draw, NULL, NULL)) return 0;
    gx_overlay_hook = fn;
    return 1;
}

int gx_overlay_draw(void)
{
    u32 rect[4];
    gfx_lock();
    u64 before = g_present_draws + g_present_copies;
    gfx_screen_rect(g_gfx.frame_w, g_gfx.frame_h, g_gfx.wide_k, g_gfx.tall_k, rect);
    for (unsigned i = 0; i < gx_overlay_count; i++)
        overlays[i].draw(g_gfx.dev, g_gfx.ctx, g_gfx.frame_rtv, rect, overlays[i].ctx);
    int drew = g_present_draws + g_present_copies != before;
    gfx_unlock();
    return drew;
}

void gx_display_remove(u32 owner)
{
    for (unsigned i = 0; i < layer_count; ++i) {
        if (layers[i].owner != owner) continue;
        if (!layers[i].filter) --unfiltered_layers;
        --layer_count;
        memmove(layers + i, layers + i + 1, (layer_count - i) * sizeof *layers);
        memset(layers + layer_count, 0, sizeof *layers);
        gx_scene_edit = NULL;
        if (!layer_count) gx_scene_hook = NULL;
        break;
    }
    if (owner == proj_owner) gx_proj_hook = NULL, proj_owner = 0;
    if (owner == span_owner) span_draw = NULL, span_owner = 0;
    if (owner == skip_owner) gx_draw_skip_hook = NULL, skip_ctx = NULL, skip_owner = 0, skip_filter = NULL;
    for (unsigned i = 0; i < gx_overlay_count; i++) {
        if (overlays[i].owner != owner) continue;
        if (overlays[i].draw == simple_draw) gx_overlay_hook = NULL;
        --gx_overlay_count;
        memmove(overlays + i, overlays + i + 1, (gx_overlay_count - i) * sizeof *overlays);
        memset(overlays + gx_overlay_count, 0, sizeof *overlays);
        break;
    }
}
