/* Never cut a JSON string or an object to meet the clipboard budget.
 * Oversize maps and builds stay in the full disk document. */
#include <stdlib.h>
#include <string.h>
#include "scene_json.h"
#include "scene_host.h"

int scene_prompt(const Json *doc, const char *path)
{
    Json prompt = {0};
    char env[1024];
    if (!doc->p) return 0;
    json_put(&prompt, "Investigate the reported frame. Use capture.json and how_to_reach to reproduce it.\n\n");
    if (doc->n + prompt.n < 6000) json_put(&prompt, doc->p);
    else {
        const char *end = strstr(doc->p, ",\n  \"how_to_reach\":");
        if (end && end - doc->p < 4600) {
            json_put(&prompt, doc->p);
            prompt.n -= doc->n - (u32)(end - doc->p);
        } else {
            json_put(&prompt, "{\"format\":\"dcport_scene_dump_v1\",\"schema_rev\":2,\"problem\":\"\"");
            const char *start = strstr(doc->p, ",\n  \"anomalies\":");
            const char *crash = strstr(doc->p, ",\n  \"last_crash\":");
            if (crash) end = crash;
            if (start && end && end > start && end-start < 4400) {
                json_put(&prompt, start);
                prompt.n -= (u32)strlen(end);
            }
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
    return ok;
}
