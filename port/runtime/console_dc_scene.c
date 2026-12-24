/* What the Dreamcast adds to a scene dump (base/console.h): the PowerVR's registers as the renderer holds them, the
 * last scene's lists, the texture cache and pack, the autosort pool, the AICA's voices, the disc and the SH-4; and the
 * live numbers of a frame's telemetry. The translated code keeps no pc or pr of its own, so none is written. */
#include <math.h>
#include "port.h"
#include "platform.h"
#include "console.h"
#include "scene_json.h"
#include "aica.h"
#include "sh4_context.h"
#include "../pvr/pvr_int.h"

static double finite(f32 v) { return isfinite(v) ? (double)v : 0.0; }

static void hex_list(Json *j, const char *name, const u32 *v, u32 n)
{
    json_f(j, ", \"%s\": [", name);
    for (u32 i = 0; i < n; i++) json_f(j, "%s\"%08x\"", i ? ", " : "", v[i]);
    json_put(j, "]");
}

static void voices(u32 mask[2])
{
    mask[0] = mask[1] = 0;
    for (u32 v = 0; v < 64u; v++) mask[v >> 5] |= (u32)(aica_voice_playing(v) != 0) << (v & 31u);
}

void console_scene_extra(struct Json *j)
{
    PvrTexStats t;
    Sh4Context c;
    u32 pool, peak, over, mask[2], lba, count;
    u64 bytes;
    pvr_tex_stats(&t);
    pvr_oit_stats(&pool, &peak, &over);
    voices(mask);
    host_disc_last(&lba, &count, &bytes);
    sh4_context_save(&c);
    json_f(j, ",\n    \"pvr\": {\"clip\": [%u, %u, %u, %u], \"stride\": %u, \"cheap_shadow\": %d, \"fog_color\": \"%08x\", "
              "\"fog_vertex\": \"%08x\", \"fog_density\": \"%04x\", \"clamp_min\": \"%08x\", \"clamp_max\": \"%08x\"",
           g_pvr.clip[0], g_pvr.clip[1], g_pvr.clip[2], g_pvr.clip[3], g_pvr.stride, g_pvr.shadow, g_pvr.fog_color,
           g_pvr.fog_vertex, g_pvr.fog_density, g_pvr.clamp_min, g_pvr.clamp_max);
    hex_list(j, "background_argb", g_pvr.bg_argb, 3);
    json_put(j, ", \"background_xyz\": [");
    for (int i = 0; i < 3; i++)
        json_f(j, "%s[%.6g, %.6g, %.6g]", i ? ", " : "", finite(g_pvr.bg_xyz[i][0]), finite(g_pvr.bg_xyz[i][1]), finite(g_pvr.bg_xyz[i][2]));
    json_f(j, "],\n      \"batches\": {\"opaque\": %u, \"opaque_modifier\": %u, \"translucent\": %u, \"translucent_modifier\": %u, "
              "\"punch_through\": %u},\n", g_ta_batches[PVRX_LIST_OPAQUE], g_ta_batches[PVRX_LIST_OPAQUE_MOD],
           g_ta_batches[PVRX_LIST_TRANSLUCENT], g_ta_batches[PVRX_LIST_TRANS_MOD], g_ta_batches[PVRX_LIST_PUNCH]);
    json_f(j, "      \"autosort\": {\"pool\": %u, \"peak\": %u, \"overflows\": %u},\n", pool, peak, over);
    json_f(j, "      \"textures\": {\"cached\": %u, \"decoded\": %llu, \"decode_ms\": %llu, \"kept\": %llu, \"changed\": %llu, \"memory_writes\": %llu},\n",
           t.entries, t.decodes, t.decode_us / 1000u, t.kept, t.changed, t.writes);
    json_f(j, "      \"texture_pack\": {\"on\": %s, \"loaded\": %u, \"loaded_early\": %u, \"held_back\": %u, \"draw_waits\": %u, "
              "\"wait_ms\": %.1f, \"longest_wait_ms\": %.1f}}",
           pvr_pack_choice() ? "true" : "false", t.pack_kicks, t.pack_early, t.pack_dropped, t.pack_waits, (double)t.pack_wait_us / 1000.0,
           (double)t.pack_wait_max_us / 1000.0);
    json_f(j, ",\n    \"aica\": {\"voices_playing\": \"%08x%08x\", \"device_gaps\": %u, \"cd_status\": \"%02x\"}", mask[1], mask[0],
           gfx_audio_gaps(), host_cd_status());
    json_f(j, ",\n    \"disc\": {\"last_lba\": %d, \"last_sectors\": %u, \"bytes_read\": %llu}", (int)lba, count, bytes);
    json_f(j, ",\n    \"sh4\": {\"sr\": \"%08x\", \"gbr\": \"%08x\", \"fpscr\": \"%08x\", \"t\": %u", c.sr, c.gbr, c.fpscr, c.t);
    hex_list(j, "saved", c.gs, 7);
    hex_list(j, "fr", c.fr, 16);
    hex_list(j, "xf", c.xf, 16);
    json_put(j, "}");
}

static void telemetry(ConsoleTelemetry *t, Json *x)
{
    PvrTexStats s;
    u32 pool, peak, over, mask[2];
    pvr_tex_stats(&s);
    pvr_oit_stats(&pool, &peak, &over);
    voices(mask);
    t->underruns = gfx_audio_gaps();
    json_f(x, ",\"pvr\":{\"batches\":[%u,%u,%u,%u,%u],\"textures\":%u,\"decoded\":%llu,\"decode_ms\":%llu,\"pack_loaded\":%u,\"pack_waits\":%u,"
              "\"pack_wait_ms\":%llu,\"autosort_peak\":%u,\"autosort_pool\":%u,\"autosort_overflows\":%u}",
           g_ta_batches[0], g_ta_batches[1], g_ta_batches[2], g_ta_batches[3], g_ta_batches[4], s.entries, s.decodes,
           s.decode_us / 1000u, s.pack_kicks, s.pack_waits, s.pack_wait_us / 1000u, peak, pool, over);
    json_f(x, ",\"aica\":{\"voices\":\"%08x%08x\"}", mask[1], mask[0]);
}

void dc_telemetry_begin(void) { console_telemetry = telemetry; }
