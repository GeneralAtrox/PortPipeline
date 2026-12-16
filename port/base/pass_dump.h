/* One capture owner per renderer. Keep the last picture of each target until present
 * identifies the backbuffer. Nearest existing: frame_capture.h - raw events and PNGs. */
#ifndef PORT_PASS_DUMP_H
#define PORT_PASS_DUMP_H
#include <stdlib.h>
#include <string.h>
#include "frame_capture.h"
#include "scene_host.h"

typedef struct PassPicture {
    const char *kind;
    char state[192];
    u32 rt, w, h, first, count, changed, upper, box[4], displayed, source;
    u8 *last;
} PassPicture;
static struct {
    const char *root;
    char dir[260];
    u32 frames[8], n, frame, count, draws;
    PassPicture *pass;
} pd;
static inline void pd_options(void)
{
    if (pd.root) return;
    pd.root = "passes";
    for (int i = 1; i + 1 < __argc; i++) {
        const char *s = __argv[i + 1];
        if (!strcmp(__argv[i], "--dump-passes-dir")) pd.root = s;
        if (strcmp(__argv[i], "--dump-passes")) continue;
        while (*s && pd.n < 8) {
            char *end;
            unsigned long v = strtoul(s, &end, 10);
            if (*s < '0' || *s > '9' || !v || (*end && *end != ',')) break;
            pd.frames[pd.n++] = v;
            s = *end ? end + 1 : end;
        }
    }
}
static inline u32 pd_next(u32 after)
{
    u32 next = 0;
    pd_options();
    for (u32 i = 0; i < pd.n; i++)
        if (pd.frames[i] > after && (!next || pd.frames[i] < next)) next = pd.frames[i];
    return next;
}
static inline int pd_begin(u32 frame)
{
    if (pd.pass) return pd.frame == frame;
    if (!frame || pd_next(frame - 1) != frame) return 0;
    int n = pd.n > 1 ? snprintf(pd.dir, sizeof pd.dir, "%s\\frame_%05u", pd.root, frame)
                     : snprintf(pd.dir, sizeof pd.dir, "%s", pd.root);
    if (n <= 0 || (size_t)n >= sizeof pd.dir || !scene_make_dir(pd.dir)) return 0;
    pd.frame = frame;
    pd.pass = (PassPicture *)calloc(512, sizeof *pd.pass);
    return pd.pass != NULL;
}

/* State is a JSON member list made from renderer constants and numeric registers. */
static inline void pd_picture(const char *kind, u32 draws, u32 rt, u32 w, u32 h, const u8 *rgba, const char *state)
{
    if (!pd.pass || !rgba || !w || !h || pd.count == 512) return;
    size_t bytes = (size_t)w * h * 4;
    u8 *delta = (u8 *)malloc(bytes), *prev = NULL;
    PassPicture *p = &pd.pass[pd.count];
    char path[300];
    if (!delta) return;
    for (PassPicture *q = p; q != pd.pass;) {
        --q;
        if (q->rt == rt && q->w == w && q->h == h) { prev = q->last; q->last = NULL; break; }
    }
    p->kind = kind, p->rt = rt, p->w = w, p->h = h, p->first = pd.draws, p->count = draws;
    strcpy_s(p->state, sizeof p->state, state);
    for (u32 k = 0; k < w * h; k++) {
        u32 diff = 0, x = k % w, y = k / w;
        for (u32 c = 4*k; c < 4*k+3; c++) {
            int d = 4 * abs((int)rgba[c] - (prev ? prev[c] : 0));
            delta[c] = (u8)(d > 255 ? 255 : d), diff |= (u32)d;
        }
        delta[4*k+3] = 255;
        if (!diff) continue;
        if (!p->changed || x < p->box[0]) p->box[0] = x;
        if (!p->changed || y < p->box[1]) p->box[1] = y;
        if (x >= p->box[2]) p->box[2] = x+1;
        if (y >= p->box[3]) p->box[3] = y+1;
        p->changed++, p->upper += (u32)(y < h/2);
    }
    free(prev);
    snprintf(path, sizeof path, "%s\\pass_%03u.png", pd.dir, pd.count);
    int ok = fcap_write_png(path, w, h, rgba, 4*w);
    snprintf(path, sizeof path, "%s\\delta_%03u.png", pd.dir, pd.count);
    if (!ok || !fcap_write_png(path, w, h, delta, 4*w)) { free(delta); memset(p, 0, sizeof *p); return; }
    memcpy(delta, rgba, bytes), p->last = delta, pd.count++, pd.draws += draws;
}
static inline void pd_finish(const char *console, u32 bb, u32 w, u32 h)
{
    char path[300];
    FILE *f = NULL;
    if (!pd.pass) return;
    snprintf(path, sizeof path, "%s\\passes.json", pd.dir);
    if (!fopen_s(&f, path, "wb") && f) {
        fprintf(f, "{\"schema\":\"phangrade.gpu_passes.v1\",\"console\":\"%s\",\"frame\":%u,\"backbuffer_size\":[%u,%u],"
                   "\"totals\":{\"passes\":%u,\"draws\":%u,\"pngs\":%u},\"passes\":[\n", console, pd.frame, w,h,pd.count,pd.draws,pd.count);
        for (u32 i = 0; i < pd.count; i++) {
            PassPicture *p = pd.pass + i;
            fprintf(f, "%s{\"pass_index\":%u,\"kind\":\"%s\",\"draw_start\":%u,\"draw_count\":%u,\"rt\":{\"handle\":\"0x%08X\","
                       "\"is_backbuffer\":%s,\"index\":%u,\"size\":[%u,%u]},\"pass_png\":\"pass_%03u.png\",\"pixel_delta\":{"
                       "\"changed_pixels\":%u,\"upper_half_changed_pixels\":%u,\"changed_bbox_px\":[%u,%u,%u,%u]},\"state_summary\":{%s},\"draws\":[",
                    i ? "," : "",i,p->kind,p->first,p->count,p->rt,p->rt == bb || p->displayed ? "true" : "false",p->rt,p->w,p->h,i,
                    p->changed,p->upper,p->box[0],p->box[1],p->box[2],p->box[3],p->state);
            for (u32 j = 0; j < p->count; j++) fprintf(f, "%s{\"draw_index\":%u}", j ? "," : "", p->first+j);
            fputs("]}\n", f);
        }
        fputs("]}\n", f), fclose(f);
    }
    for (u32 i = 0; i < pd.count; i++) free(pd.pass[i].last);
    free(pd.pass), pd.pass = NULL, pd.count = pd.draws = 0;
}
#endif
