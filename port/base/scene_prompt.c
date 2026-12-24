/* Never cut a JSON string or an object to meet the clipboard budget.
 * Oversize maps and builds stay in the full disk document. */
#include <stdlib.h>
#include <string.h>
#include "scene_json.h"
#include "scene_host.h"
#include "scrub_pick.h"
#include "scene_dump_doc.h"

/* The clipboard keeps the picked draws in their compact form (fewer textures and callers, no per-pixel layer list). The
 * document on disk has the full one. */
static const char *compact(const Json *doc, Json *sel)
{
    const char *a = strstr(doc->p, ",\n  \"capture_resolution\":"), *b = strstr(doc->p, ",\n  \"how_to_reach\":");
    if (!a || !b || b < a) return NULL;
    scrub_pick_write_json(sel, 1, strstr(a, "\"native\":true") != NULL && strstr(a, "\"native\":true") < b);
    return b;
}

int scene_prompt(const Json *doc, const char *path)
{
    Json prompt = {0};
    char env[1024];
    Json cut = {0}, sel = {0};
    const char *tail;
    if (!doc->p) return 0;
    if ((tail = compact(doc, &sel)) != NULL) { /* the document with the compact selection, for the budget below */
        json_put(&cut, doc->p);
        cut.n = (u32)(strstr(doc->p, ",\n  \"capture_resolution\":") - doc->p);
        json_put(&cut, sel.p);
        json_put(&cut, tail);
        doc = &cut;
    }
    json_put(&prompt, "Investigate the reported frame. Use capture.json and how_to_reach to reproduce it.\n\n");
    if (doc->n + prompt.n < 6000) json_put(&prompt, doc->p);
    else {
        const char *end = strstr(doc->p, ",\n  \"how_to_reach\":");
        if (end && end - doc->p < 4600) {
            json_put(&prompt, doc->p);
            prompt.n -= doc->n - (u32)(end - doc->p);
        } else {
            json_put(&prompt, "{\"format\":\"dcport_scene_dump_v1\",\"schema_rev\":" SCENE_DUMP_SCHEMA_REV_TEXT ",\"problem\":\"\"");
            const char *start = strstr(doc->p, ",\n  \"anomalies\":");
            const char *crash = strstr(doc->p, ",\n  \"last_crash\":");
            const char *pick = strstr(doc->p, ",\n  \"capture_resolution\":");
            if (crash) end = crash;
            if (pick && start && pick > start && (!end || pick < end)) end = pick; /* the selection is added once, below */
            if (start && end && end > start && end-start + sel.n < 4400) {
                json_put(&prompt, start);
                prompt.n -= (u32)strlen(end);
            }
            if (sel.p) json_put(&prompt, sel.p); /* what the person picked outranks the anomaly list */
        }
        json_put(&prompt, ",\"capture\":{\"json\":");
        json_str(&prompt, path, 520);
        json_put(&prompt, "}}\n");
    }
    const char *ctx = scene_env("PHANGRADE_AGENT_CONTEXT", env, sizeof env);
    u32 size = 0;
    char *extra = ctx ? scene_read_file(ctx, 6000, &size) : NULL;
    if (extra && size && size + prompt.n + 40 < 6000) {
        json_put(&prompt, "\nPhangrade context for this run:\n");
        json_put(&prompt, extra);
    } else if (ctx && strlen(ctx) + prompt.n + 40 < 6000) json_f(&prompt, "\nPhangrade context file: %s\n", ctx);
    free(extra);
    int ok = prompt.p && prompt.n < 6000 && scene_clipboard(prompt.p);
    free(prompt.p);
    free(cut.p);
    free(sel.p);
    return ok;
}

/* What was wrong, as far as the numbers show it: the lines a person and an agent read first. */
static void headline(Json *p, const Json *doc, const DumpState *st, u32 vb, u32 frame)
{
    char line[400], flags[300] = "";
    const char *a = doc->p ? strstr(doc->p, "\"anomalies\":[") : NULL, *e = a ? strchr(a, ']') : NULL;
    json_f(p, "%.80s (%.24s), build %.120s, vertical blank %u, frame %u.\n", port_console.game, port_console.name,
           port_console.version, vb, frame);
    if (e && e > a + 13 && (size_t)(e - a - 13) < sizeof flags) {
        u32 n = 0;
        for (const char *c = a + 13; c < e; c++)
            if (*c != '"') flags[n++] = *c;
        json_f(p, "Flags: %s\n", flags);
    }
    if (st->hitch && hitch_headline(st->hitch, line, sizeof line)) json_f(p, "%s\n", line);
    if (st->sound && st->sound->gaps_seen) json_f(p, "Sound: %u gaps this run (audio/audio_diag.json).\n", st->sound->gaps_seen);
    if (scrub_pick_selected_count()) json_f(p, "%u draws were picked by hand: capture.json, selected_draws.\n", scrub_pick_selected_count());
}

char *scene_prompt_clip(const Json *doc, const DumpState *st, u32 vb, u32 frame)
{
    Json p = {0};
    json_put(&p, "Investigate the reported frame. The bundle is one zip with the picture, state, input, logs, sound and long ticks.\n\n");
    headline(&p, doc, st, vb, frame);
    json_put(&p, "\nIn PortPipeline: py -3.12 port/tools/scene_bundle.py inspect \"");
    json_put(&p, st->zip ? st->zip : "<bundle>");
    json_put(&p, "\"\nThen, with the same path:\n");
    if (st->frame) json_put(&p, "  py -3.12 port/tools/frame_capture_view.py <bundle>   (what drew, what was skipped)\n");
    json_put(&p, "  py -3.12 tools/scene_dump_states.py --bundle <bundle>   (the commands that reach this frame here)\n"
                 "Without the tools: read prompt.txt, capture.json and manifest.json inside it.\n");
    return p.p;
}

#define PROMPT_DOC_MAX 32768u

void scene_prompt_full(Json *p, const Json *doc, const DumpState *st, u32 vb, u32 frame)
{
    json_put(p, "Investigate the reported frame. This bundle holds all there is of it; paths below are inside it.\n\n");
    headline(p, doc, st, vb, frame);
    json_put(p, "\nWhat is here (manifest.json lists every file, and says why a part is missing):\n"
                "- capture.json: the scene, how to reach it, the build, the log's warnings, telemetry.\n"
                "- screenshot.bmp; pixel_id/: which draw made each pixel, when the Scrubber recorded it.\n"
                "- perf/hitches.json: the worst ticks and draws of the run, each split by cause. Start here for a stutter.\n"
                "- audio/audio.wav: the last seconds heard before the report; audio_diag.json: gaps and each output's queue.\n"
                "- state/capture.state, input/session.ptrec: load the state, or replay from boot, to reach the frame.\n"
                "- frame/: the next frame draw by draw (summary.json, frame.jsonl, pictures).\n"
                "- logs/: the run's log, and co-op partners'. crash/: a crash's dump and recording.\n"
                "- config/: the build, the PC and the player's settings.\n\n"
                "In PortPipeline:\n"
                "  py -3.12 port/tools/scene_bundle.py inspect <bundle.zip>\n"
                "  py -3.12 port/tools/scene_bundle.py unpack <bundle.zip> --out <folder> --exe <port.exe> --disc <game media>\n"
                "  py -3.12 port/tools/frame_capture_view.py <bundle.zip>\n\n");
    if (!doc->p || doc->n > PROMPT_DOC_MAX) return;
    json_put(p, "capture.json:\n");
    json_put(p, doc->p);
}
