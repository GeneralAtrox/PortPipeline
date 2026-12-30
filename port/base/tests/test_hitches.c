/* Link play_hitch.c, play_hitch_json.c and scene_json.c with /Gy /link /opt:ref. */
#include <windows.h>
#include <stdarg.h>
#include <stdlib.h>
#include "play_hitch.h"
#include "frame_diag.h"
#include "scene_json.h"

const SceneField scene_fields[1] = {0};
const SceneRule scene_rules[1] = {0};
const u32 scene_field_count = 0, scene_rule_count = 0;
const u8 *console_guest_ptr(u32 addr, u32 size) { (void)addr; (void)size; return NULL; }
char *scene_read_file(const char *path, u32 max, u32 *size) { (void)path; (void)max; (void)size; return NULL; }
int g_play_stats = 1;
int play_stats_loading(void) { return 0; }
void audio_out_snapshot(SoundSnapshot *s) { *s = (SoundSnapshot){0}; }
u32 port_vblank_count(void) { return 42; }
void port_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

int main(void)
{
    HitchLog log;
    Json j = {0};
    u64 start = hitch_begin();
    hitch_input_end(HI_SCAN, start - 100);
    hitch_input_done(start);
    if (!hitch_in_ticks[HI_SCAN] || hitch_ticks[HT_INPUT] != hitch_in_ticks[HI_SCAN] || hitch_calls[HT_INPUT] != 1) return 1;
    hitch_reset();
    if (hitch_in_ticks[HI_SCAN] || hitch_ticks[HT_INPUT] || hitch_calls[HT_INPUT]) return 2;
    /* Synthetic 1 MHz clock, exactly either side of the logging boundary. */
    for (u32 us = 999; us <= 1000; ++us) {
        hitch_ticks[HT_INPUT] = us;
        hitch_in_ticks[HI_POLL] = us - 600;
        hitch_in_ticks[HI_GAMELOG] = 600;
        hitch_draw_begin();
        hitch_tick(110000, 3000, 1000000, 60, 0);
    }
    hitch_ticks[HT_INPUT] += 1500;
    hitch_in_ticks[HI_RUMBLE] = 1500;
    hitch_draw(30000, 1000000, 0);
    hitch_snapshot(&log);
    hitch_json(&j, &log);
    if (!j.p) return 3;
    puts(j.p);
    free(j.p);
    return 0;
}
