/* What capture.json and the clipboard prompt say of the draws picked in the Scrubber (scrub_pick.h). The document on disk
 * has every field of every pick. The prompt has room for a few thousand bytes, so its picks step down through shorter
 * forms, then give the total and point to the full list if even the shortest form is too long.
 * Nearest existing: scrub_pick_out.c - the probe, the overlay and the selection these are written from; at the line limit. */
#include <stdlib.h>
#include <string.h>
#include "scrub_pick_int.h"
#include "scene_json.h"
#include "frame_diag.h"

/* The prompt's whole "capture_resolution" and "selected_draws" text (scene_prompt.c sends under 6000 bytes in all) */
#define PROMPT_BYTES 3900u

enum { DRAW_FULL, DRAW_COMPACT, DRAW_BRIEF, DRAW_STUB, DRAW_COUNT };

static void json_hex(Json *j, const char *key, u32 v) { json_f(j, "\"%s\":\"0x%08x\"", key, v); }

/* ,"key":"text", or nothing for an empty text */
static void json_text(Json *j, const char *key, const char *s, u32 cap)
{
    if (!s[0]) return;
    json_f(j, ",\"%s\":", key);
    json_str(j, s, cap);
}

static void json_rect(Json *j, const char *key, const int r[4])
{
    json_f(j, ",\"%s\":[%d,%d,%d,%d]", key, r[0], r[1], r[2], r[3]);
}

static void json_texture(Json *j, const ScrubTexInfo *t, int form)
{
    json_f(j, "{\"slot\":%u,\"guest_addr\":\"0x%08x\",\"w\":%u,\"h\":%u,\"fmt\":%u", t->slot, t->guest_addr, t->w, t->h, t->fmt);
    json_text(j, "fmt_name", t->fmt_name, sizeof t->fmt_name);
    if (t->key64) json_f(j, ",\"key64\":\"%016llx\"", (unsigned long long)t->key64);
    if (!t->key64 || form == DRAW_FULL) json_put(j, ","), json_hex(j, "hash", t->hash);
    json_text(j, "source", t->src_pack, sizeof t->src_pack);
    if (form <= DRAW_COMPACT) json_text(j, "sampler", t->uv_smp, sizeof t->uv_smp);
    if (form == DRAW_FULL && t->mips) json_f(j, ",\"mips\":%u", t->mips);
    json_put(j, "}");
}

static void json_layers(Json *j, const ScrubHitStack *st)
{
    json_put(j, ",\"pixel_layers_at_xy\":[");
    for (u32 i = 0; i < st->count; i++) {
        const ScrubHitLayer *l = &st->layer[i];
        json_f(j, "%s{\"draw_id\":%u,\"pass_type\":\"%s\",\"depth\":%u,\"z\":%.9g,\"alpha\":%u%s}", i ? "," : "", l->draw_id,
               scrub_pass_name(l->pass_type), l->depth, (double)l->z, l->alpha, l->under ? ",\"covered_opaque\":true" : "");
    }
    json_put(j, "]");
}

static void json_state(Json *j, const ScrubDrawInfo *d, int form)
{
    json_put(j, ",\"state\":{\"blend\":");
    json_str(j, d->blend, sizeof d->blend);
    json_text(j, "depth", d->depth, sizeof d->depth);
    if (form <= DRAW_COMPACT) {
        json_text(j, "alpha_test", d->alpha_test, sizeof d->alpha_test);
        json_text(j, "fog", d->fog, sizeof d->fog);
        json_text(j, "cull", d->cull, sizeof d->cull);
        json_text(j, "stencil", d->stencil, sizeof d->stencil);
    }
    if (form == DRAW_FULL) {
        json_rect(j, "scissor", d->scissor);
        json_rect(j, "viewport", d->viewport);
        if (d->guest_vp[2]) json_rect(j, "guest_viewport", d->guest_vp);
    }
    json_put(j, "}");
}

static void json_draw(Json *j, const ScrubSel *s, const ScrubDrawInfo *d, int form)
{
    const u32 textures = form == DRAW_FULL ? 4u : form == DRAW_COMPACT ? 2u : 1u, callers = form == DRAW_FULL ? 8u : form == DRAW_COMPACT ? 4u : 2u;
    json_f(j, "\n    {\"draw_id\":%u,\"pass_type\":\"%s\",\"pixel_xy\":[%d,%d],\"bbox\":[%u,%u,%u,%u]", d->draw_id,
           scrub_pass_name(d->pass_type), s->x, s->y, d->bbox[0], d->bbox[1], d->bbox[2], d->bbox[3]);
    if (form == DRAW_STUB) {
        json_put(j, "}");
        return;
    }
    json_f(j, ",\"layer_index\":%d,\"layer_count_at_pixel\":%u", s->layer, s->stack.count);
    if (s->stack.have_rgba)
        json_f(j, ",\"final_rgba\":[%u,%u,%u,%u]", s->stack.rgba[0], s->stack.rgba[1], s->stack.rgba[2], s->stack.rgba[3]);
    if (form == DRAW_FULL) json_layers(j, &s->stack);
    json_f(j, ",\"pixel_count\":%u,\"tri_count\":%u,", d->pixel_count, d->tri_count);
    if (form <= DRAW_COMPACT) json_f(j, "\"prim\":%u,\"vtx_count\":%u,", d->prim, d->vtx_count);
    json_hex(j, "shader_vs_hash", d->shader_vs_hash);
    json_put(j, ",");
    json_hex(j, "shader_ps_hash", d->shader_ps_hash);
    if (form == DRAW_FULL) {
        json_text(j, "vs", d->vs_desc, sizeof d->vs_desc);
        json_text(j, "ps", d->ps_desc, sizeof d->ps_desc);
        json_text(j, "geometry", d->geo, sizeof d->geo);
        json_text(j, "target", d->rt_desc, sizeof d->rt_desc);
    }
    json_text(j, "vertex_path", d->vpath, sizeof d->vpath);
    json_text(j, "wide", d->wide, sizeof d->wide);
    json_put(j, ",\"textures\":[");
    for (u32 i = 0; i < d->tex_count && i < textures; i++) {
        if (i) json_put(j, ",");
        json_texture(j, &d->tex[i], form);
    }
    json_f(j, "],\"tex_total\":%u", d->tex_total > d->tex_count ? d->tex_total : d->tex_count);
    json_state(j, d, form);
    json_f(j, ",\"guest_pc\":\"0x%08x\",\"caller_stack\":[", d->guest_pc);
    for (u32 i = 0; i < d->caller_n && i < callers; i++) json_f(j, "%s\"0x%08x\"", i ? "," : "", d->caller_stack[i]);
    json_put(j, "]}");
}

static void json_picks(Json *j, int form, int native)
{
    u32 n = native && g_sp.have ? g_sp.nsel : 0, put = 0; /* the picks are of the native frame: a thumbnail has none */
    json_f(j, ",\n  \"capture_resolution\": {\"width\":%u,\"height\":%u,\"native\":%s}", native ? g_gfx.frame_w : THUMB_W,
           native ? g_gfx.frame_h : THUMB_H, native ? "true" : "false");
    if (form == DRAW_COUNT) {
        json_f(j, ",\n  \"selected_draws_count\": %u,\n  \"selected_draws_detail\": \"See selected_draws in capture.json\"", n);
        return;
    }
    json_put(j, ",\n  \"selected_draws\": [");
    for (u32 i = 0; i < n; i++) {
        const ScrubDrawInfo *d = scrub_pick_draw_info(g_sp.sel[i].id);
        if (!d) continue;
        json_put(j, put++ ? "," : "");
        json_draw(j, &g_sp.sel[i], d, form);
        if (form != DRAW_FULL && j->n > PROMPT_BYTES) return; /* discard this trial */
    }
    json_put(j, put ? "\n  ]" : "]");
    if (put && form != DRAW_FULL)
        json_f(j, ",\n  \"selected_draws_detail\": \"%u picked; every field is in selected_draws of the capture.json below\"", put);
}

/* schema_rev 3: the capture's size and the draws the person picked, ahead of "how_to_reach". */
void scrub_pick_write_json(Json *j, int compact, int native)
{
    if (!compact) {
        json_picks(j, DRAW_FULL, native);
        return;
    }
    for (int form = DRAW_COMPACT; form <= DRAW_STUB; form++) {
        Json text = {0};
        json_picks(&text, form, native);
        if (text.p && text.n <= PROMPT_BYTES) {
            json_put(j, text.p);
            free(text.p);
            return;
        }
        free(text.p);
    }
    json_picks(j, DRAW_COUNT, native);
}
