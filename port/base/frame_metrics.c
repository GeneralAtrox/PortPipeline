/* Capture-time only. The thumbnail uses RGBA byte order. Bounding boxes
 * are half-open source pixel rectangles, plus the normalized equivalent. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "present.h"
#include "frame_diag.h"
#include "scene_json.h"

static int delta(const u8 *a, const u8 *b)
{
    int r = abs(a[0]-b[0]), g = abs(a[1]-b[1]), z = abs(a[2]-b[2]);
    int m = r > g ? r : g;
    return m > z ? m : z;
}

static int flat(const u8 *a)
{
    unsigned black = 0;
    double variance = 0;
    for (int c = 0; c < 3; c++) {
        u32 sum = 0, sq = 0;
        for (int i = 0; i < THUMB_PIXELS; i++) {
            unsigned v = a[i*4+c];
            sum += v, sq += v*v;
            if (!c) black += v <= 8 && a[i*4+1] <= 8 && a[i*4+2] <= 8;
        }
        double mean = (double)sum / THUMB_PIXELS;
        variance += (double)sq / THUMB_PIXELS - mean*mean;
    }
    return black > THUMB_PIXELS * 0.995 || variance < 6.0;
}

static int seam(const u8 *p, const FrameInfo *f)
{
    if (!f->sw || f->sw >= f->w) return 0;
    u32 margin = (THUMB_W - (THUMB_W*f->sw + f->w/2)/f->w)/2;
    if (margin < 3 || margin > THUMB_W/2-10) return 0;
    u32 rect[] = {margin, 0, THUMB_W-2*margin, THUMB_H};
    u32 lit = gfx_bars_lit(p, THUMB_W*4, THUMB_W, THUMB_H, rect);
    if (lit && lit < 16) return 1; /* mostly black bars with stray light */
    for (int side = 0; side < 2; side++) {
        int step = 0, inside = 0, repeats = 0, d = side ? -4 : 4;
        for (u32 y = 0; y < THUMB_H; y++) {
            const u8 *q = p + (y*THUMB_W + (side ? THUMB_W-1-margin : margin))*4;
            step += delta(q, q-d);
            repeats += delta(q-d, q-2*d) <= 2 && delta(q-d, q-(int)margin*d) <= 2;
            for (int i = 0; i < 8; i++) inside += delta(q+i*d, q+(i+1)*d);
        }
        if ((step > THUMB_H*8 && step*8 > 3.5*inside) ||
            (repeats > THUMB_H*0.98 && inside > THUMB_H*8*4)) return 1;
    }
    return 0;
}

static void compare(Json *j, const FrameInfo *f, const u8 *a, const u8 *b, int n)
{
    json_f(j, ",\"n_%d\":", n);
    if (!a || !b) { json_put(j, "null"); return; }
    u32 count = 0, lo = THUMB_W, top = THUMB_H, hi = 0, bottom = 0, sum = 0;
    int luma = 0;
    for (u32 y = 0; y < THUMB_H; y++) {
        for (u32 x = 0; x < THUMB_W; x++, a += 4, b += 4) {
            int r = a[0]-b[0], g = a[1]-b[1], z = a[2]-b[2];
            sum += (u32)(abs(r)+abs(g)+abs(z));
            luma += r*54 + g*183 + z*19;
            if (abs(r) <= 8 && abs(g) <= 8 && abs(z) <= 8) continue;
            count++;
            if (x < lo) lo = x;
            if (x >= hi) hi = x+1;
            if (y < top) top = y;
            bottom = y+1;
        }
    }
    json_f(j, "{\"changed_pct\":%.3f,\"mean_delta\":%.3f,\"luma_jump\":%.3f,\"bbox\":",
           100.0*count/THUMB_PIXELS, (double)sum/(3*THUMB_PIXELS), (double)luma/(256*THUMB_PIXELS));
    if (!count) json_put(j, "null,\"bbox_norm\":null}");
    else json_f(j, "[%u,%u,%u,%u],\"bbox_norm\":[%.4f,%.4f,%.4f,%.4f]}",
                lo*f->w/THUMB_W, top*f->h/THUMB_H, (hi*f->w+THUMB_W-1)/THUMB_W, (bottom*f->h+THUMB_H-1)/THUMB_H,
                (double)lo/THUMB_W, (double)top/THUMB_H, (double)hi/THUMB_W, (double)bottom/THUMB_H);
}

static void timing(Json *j, const char *name, Timing t)
{
    json_f(j, ",\"%s_ms\":{\"p50\":%.2f,\"p99\":%.2f,\"worst\":%.3f}", name, t.p50, t.p99, t.worst);
}

void frame_metrics(Json *j, const FrameInfo *f, u32 source, const u32 **pix)
{
    const u8 *a = (const u8 *)pix[0];
    const PlaySnapshot *p = &f->play;
    const SoundSnapshot *s = &f->sound;
    const LockSnapshot *l = &f->lock;
    const char *flags[] = {
        a && flat(a) ? "BLACK_OR_FLAT_FRAME" : NULL,
        a && seam(a, f) ? "WIDESCREEN_SEAM_BLEED" : NULL,
        s->peak > 1 || s->clipped ? "AUDIO_CLIPPING" : NULL,
        s->gaps || f->kit.underruns ? "AUDIO_UNDERRUN" : NULL,
        l->pct > 10 ? "GFX_LOCK_CONTENTION" : NULL,
        p->measured && p->make.p99 > 16.67 + 1e-9 ? "FRAME_PACING_MISS" : NULL
    };
    json_put(j, ",\n  \"anomalies\":[");
    int comma = 0;
    for (unsigned i = 0; i < sizeof flags/sizeof *flags; i++)
        if (flags[i]) json_f(j, "%s\"%s\"", comma++ ? "," : "", flags[i]);
    json_f(j, "],\n  \"frame_diff\":{\"thumb\":\"320x180\",\"frame\":%u,\"size\":[%u,%u]", source, f->w, f->h);
    compare(j, f, a, (const u8 *)pix[1], 1);
    compare(j, f, a, (const u8 *)pix[5], 5);
    compare(j, f, a, (const u8 *)pix[15], 15);
    json_put(j, ",\"flicker_pct\":");
    if (a && pix[1] && pix[2]) {
        unsigned flips = 0;
        for (int i = 0; i < THUMB_PIXELS; i++, a += 4)
            flips += delta(a, (const u8 *)&pix[1][i]) > 12 && delta(a, (const u8 *)&pix[2][i]) <= 8;
        json_f(j, "%.3f", 100.0*flips/THUMB_PIXELS);
    } else json_put(j, "null");
    json_f(j, "},\n  \"telemetry\":{\"shown_fps\":%.2f,\"fixed_clock\":%s", p->fps, host_fixed_clock() ? "true" : "false");
    json_f(j, ",\"make_samples\":%llu,\"window_start_vblank\":%u", p->samples, p->window_start_vblank);
    timing(j, "make", p->make);
    timing(j, "tick", p->tick);
    timing(j, "draw", p->draw);
    json_f(j, ",\"late_60\":%llu,\"late_144\":%llu,\"repeated_slots\":%llu,\"bar_60_pass\":%s,"
              "\"draws_frame\":%llu,\"draws_total\":%llu,"
              "\"gfx_lock\":{\"takes\":%llu,\"waits\":%llu,\"wait_ms\":%.3f,\"wait_pct\":%.3f,\"dropped\":%u},"
              "\"sound\":{\"gaps\":%llu,\"gap_us\":%llu,\"queued_ms\":%.1f,\"trim_pct\":%.4f,\"ppm\":%d,"
              "\"underruns\":%llu,\"peak\":%.6f,\"clipped_samples\":%llu}",
           p->late60, p->late144, p->repeat, !p->measured ? "null" : p->pass ? "true" : "false",
           f->kit.draws_frame, f->kit.draws_total, l->takes, l->waits, (double)l->us/1000, l->pct, l->dropped,
           s->gaps, s->gap_us, s->queued_ms, s->trim_pct, s->ppm, f->kit.underruns, s->peak, s->clipped);
    json_put(j, f->extra);
    json_put(j, "}");
}
