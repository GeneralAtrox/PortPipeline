/* Never cut a JSON string or an object to meet the clipboard budget.
 * Oversize maps and builds stay in the full disk document. */
#include <stdlib.h>
#include <string.h>
#include "scene_json.h"
#include "scene_host.h"
#include "scrub_pick.h"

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
