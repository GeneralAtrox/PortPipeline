/* The long ticks and draws as JSON (play_hitch.h): the bundle's perf/hitches.json and capture.json's summary. */
#include <string.h>
#include "play_hitch.h"
#include "play_stats.h"
#include "scene_json.h"

/* The tag as a JSON key: "file I/O" is the log's word for file_io. */
static const char *key(int which) { return which == HT_FILE ? "file_io" : hitch_name(which); }

static const char *const input_keys[HI_COUNT] = {"poll", "events", "scan", "pads", "session", "gamelog", "rumble"};

static void one(Json *j, const HitchRecord *r)
{
    json_f(j, "{\"kind\":\"%s\",\"vblank\":%u,\"wall_s\":%.3f,\"total_ms\":%.3f,\"dominant_cause\":\"%s\",\"parts_ms\":{",
           r->draw ? "draw" : "tick", r->vblank, r->wall_ms / 1000.0, r->us / 1000.0, key(hitch_top(r)));
    for (int i = 0; i < HT_COUNT; i++)
        if (r->part_us[i]) json_f(j, "\"%s\":%.3f,", key(i), r->part_us[i] / 1000.0);
    json_f(j, "\"cpu_other\":%.3f},\"wait_ms\":%.3f,\"loading_window\":%s,\"disc_bytes\":%u,\"shaders\":%u,"
              "\"tex_uploads\":%u,\"audio_gaps_so_far\":%u", hitch_other_us(r) / 1000.0, r->wait_us / 1000.0,
           r->loading ? "true" : "false", r->disc_bytes, r->calls[HT_SHADER], r->calls[HT_TEX_UPLOAD], r->gaps);
    if (r->part_us[HT_INPUT]) {
        json_put(j, ",\"input_parts_ms\":{");
        for (int i = 0; i < HI_COUNT; i++) json_f(j, "%s\"%s\":%.3f", i ? "," : "", input_keys[i], r->input_us[i] / 1000.0);
        json_put(j, "}");
    }
    json_put(j, "}");
}

static void list(Json *j, const char *name, const HitchRecord *r, u32 n)
{
    json_f(j, ",\n  \"%s\": [", name);
    for (u32 i = 0; i < n; i++) {
        json_put(j, i ? ",\n    " : "\n    ");
        one(j, &r[i]);
    }
    json_put(j, n ? "\n  ]" : "]");
}

static void bands(Json *j, const HitchLog *h)
{
    static const char *const label[HITCH_BANDS] = {"to_16.7", "16.7_25", "25_50", "50_100", "100_250", "250_1000", "over_1000"};
    json_put(j, "\"late_histogram\":{");
    for (int i = 0; i < HITCH_BANDS; i++) json_f(j, "%s\"%s\":%u", i ? "," : "", label[i], h->bands[i]);
    json_put(j, "}");
}

void hitch_json(Json *j, const HitchLog *h)
{
    json_f(j, "{\n  \"format\": \"port_hitches_v1\",\n  \"measured\": %s,\n  \"threshold_ms\": %.1f,\n  \"hitches_seen\": %u,\n  ",
           g_play_stats > 0 ? "true" : "false", HITCH_MIN_US / 1000.0, h->seen);
    bands(j, h);
    json_f(j, ",\n  \"bucket_totals_ms\": {\"all_ticks\":%.1f", h->ticks_ms);
    for (int i = 0; i < HT_COUNT; i++) json_f(j, ",\"%s\":%.1f", key(i), h->total_ms[i]);
    json_put(j, "}");
    json_put(j, ",\n  \"input_bucket_totals_ms\": {");
    for (int i = 0; i < HI_COUNT; i++) json_f(j, "%s\"%s\":%.3f", i ? "," : "", input_keys[i], h->input_total_ms[i]);
    json_put(j, "}");
    list(j, "worst_ticks", h->ticks, h->tick_n);
    list(j, "worst_draws", h->draws, h->draw_n);
    list(j, "recent_hitches", h->recent, h->recent_n);
    json_put(j, ",\n  \"note\": \"measured false: a check run (fixed clock, replay or no window) keeps no play times; "
                "--play-summary on forces them. cpu_other is the game's own code and anything not timed. Parts can overlap. "
                "wait_ms is the wait for the next blank inside the tick.\"\n}\n");
}

void hitch_summary_json(Json *j, const HitchLog *h)
{
    json_f(j, "{\"measured\":%s,\"hitches_seen\":%u,", g_play_stats > 0 ? "true" : "false", h->seen);
    bands(j, h);
    json_put(j, ",\"worst_ticks\":[");
    for (u32 i = 0; i < h->tick_n && i < 3; i++) {
        if (i) json_put(j, ",");
        one(j, &h->ticks[i]);
    }
    json_put(j, "],\"worst_draws\":[");
    for (u32 i = 0; i < h->draw_n && i < 2; i++) {
        if (i) json_put(j, ",");
        one(j, &h->draws[i]);
    }
    json_put(j, "]}");
}

int hitch_headline(const HitchLog *h, char *out, u32 cap)
{
    const HitchRecord *r = &h->ticks[0];
    if (!h->tick_n || r->us < 100000u) {
        if (!h->draw_n || h->draws[0].us < 100000u) return 0;
        r = &h->draws[0];
    }
    int top = hitch_top(r);
    sprintf_s(out, cap, "Worst hitch: %s of %.1f ms at vblank %u, mostly %s (%.1f ms)%s; read from disc %u bytes, %u hitches in all",
              r->draw ? "a draw" : "a tick", r->us / 1000.0, r->vblank, key(top),
              (top == HT_COUNT ? hitch_other_us(r) : r->part_us[top]) / 1000.0, r->loading ? " while loading" : "", r->disc_bytes,
              h->seen);
    return 1;
}
