/* Private to sat_text.c. Compose and post overlays for the current frame. */
/* one item's dots (g_on: lit where the lettering changed the picture) at picture dot X0, Y0: its image, else the same
 * lettering in an older colour, else the original lettering's own dots for this frame */
static u32 g_dots[MAXDOT];
static u8 g_on[MAXDOT];
static int (*g_first_now)(int tag);
static u32 g_n_now, g_n_slow, g_steps_older; /* --clear-text-steps older: only a shape's first sight made at once (U130) */

/* a game: tags whose every new image (each fade step too) is made at once; U130's first sight only left a dark one standing (U143) */
void sat_text_first_now(int (*fn)(int tag)) { g_first_now = fn; }
static void show(u32 *px, u32 pw, u32 pox, int X0, int Y0, int w, int h, int tag, int k, int *stand, int *older)
{
    u64 key;
    Img *m;
    if (!g_stand_every || ++g_stand_k % g_stand_every) { /* --clear-text-stand N (a test aid): every Nth item stands in */
        LARGE_INTEGER t0, t1, f;
        Img *old;
        int first;
        item_key(tag, k, w, h, g_on, g_dots, &key);
        old = g_shape[key % SHAPES];
        if (old && (old->skey != key || !old->ready)) old = NULL;
        first = g_first_now && g_first_now(tag) && (!old || !g_steps_older); /* made below (sent, it waits behind the queue) */
        if (!first && (m = image(X0 - (int)pox, Y0, w, h, tag, k, g_dots, g_on, 0, 0)) != NULL) {
            g_shape[m->skey % SHAPES] = m;
            add((float)X0, (float)Y0, (float)w, (float)h, m);
            return;
        }
        if (old && !first) {
            add((float)X0, (float)Y0, (float)w, (float)h, old), *older = 1;
            return;
        }
        QueryPerformanceCounter(&t0);
        if (first && (m = image(X0 - (int)pox, Y0, w, h, tag, k, g_dots, g_on, 0, 1)) != NULL) {
            double ms;
            QueryPerformanceCounter(&t1), QueryPerformanceFrequency(&f), ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
            if (ms > 8.0 && g_n_slow++ < 20) port_log("clear text: tag %x, %dx%d, its first sight made at once in %.1f ms (%u waited so far)\n", (unsigned)tag, w, h, ms, g_n_waited);
            g_shape[m->skey % SHAPES] = m, g_n_now++; /* made now (sat_text_first_now) */
            add((float)X0, (float)Y0, (float)w, (float)h, m);
            return;
        }
    }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (g_on[y * w + x]) {
                u32 p = (u32)(Y0 + y) * pw + (u32)(X0 + x);
                px[p] = sat_text_with[p];
                if (g_sp_rec) g_sp_pos[g_sp_n] = p, g_sp_col[g_sp_n++] = px[p]; /* for sat_frame (sat_v2p_standins) */
            }
    *stand = 1;
}

/* after a compose: each item's dots to its image; the sprites' (the slot's mask) and the planes' (sat_text_v2.c's map).
 * px is sat_frame, or (--vdp2 gpu, sat_vdp2.c) the items' dots made by the CPU alone: then the stand-ins go into
 * sat_frame through sat_v2p_standins, which reads this picture from the GPU first. */
void sat_text_frame(u32 *px, u32 pw, u32 ph, u32 pox)
{
    const Slot *sl = g_used;
    int k, stand = 0, older = 0;
    g_sp_n = 0, g_sp_rec = px && px != sat_frame;
    if (!px) g_used = NULL, g_cur_n = 0; /* a blank picture */
    if ((!sl && !sat_text_v2_n) || !px) return;
    k = sat_text_scale();
    for (int i = 0; sl && i < sl->n; i++) {
        const Item *t = &sl->it[i];
        int X0 = t->x0 + (int)pox, Y0 = t->y0, w = t->w, h = t->y1 - t->y0 + 1, lit = 0;
        if (X0 < 0 || Y0 < 0 || X0 + w > (int)pw || Y0 + h > (int)ph) continue;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                u32 o = (((u32)(Y0 + y) << sl->sh) + (u32)(t->x0 + x + sl->ox)) * 2u & (sl->bytes - 1u), p = (u32)(Y0 + y) * pw + (u32)(X0 + x), j = (u32)(y * w + x);
                g_on[j] = sl->mask[o >> 1] == (u16)(i + 1) && sat_text_with[p] != px[p];
                g_dots[j] = g_on[j] ? sat_text_with[p] : px[p];
                lit += g_on[j];
            }
        if (lit) show(px, pw, pox, X0, Y0, w, h, t->tag, k, &stand, &older);
    }
    for (int i = 0; i < sat_text_v2_n; i++) {
        const SatTextV2Item *t = &sat_text_v2_it[i];
        int lit = 0;
        if (t->x + t->w > (int)pw || t->y + t->h > (int)ph) continue;
        for (int y = 0; y < t->h; y++)
            for (int x = 0; x < t->w; x++) {
                u32 p = (u32)(t->y + y) * pw + (u32)(t->x + x), j = (u32)(y * t->w + x);
                g_on[j] = sat_text_v2_map[p] == (u16)(i + 1) && sat_text_with[p] != px[p];
                g_dots[j] = g_on[j] ? sat_text_with[p] : px[p];
                lit += g_on[j];
            }
        if (lit) show(px, pw, pox, t->x, t->y, t->w, t->h, t->tag, k, &stand, &older);
    }
    if (g_sp_n) sat_v2p_standins(g_sp_pos, g_sp_col, g_sp_n);
    g_n_frames++, g_n_stand += stand, g_n_older += older;
    if (g_async > 0 && (g_n_frames % 1000u == 0 || g_n_frames == 100u || g_n_frames == 200u || g_n_frames == 300u || g_n_frames == 500u))
        port_log("clear text: %u pictures: %u images made (%u ahead of time, %u at first sight), %u pictures with an original standing in, %u with an older colour\n",
                 g_n_frames, g_n_made, g_n_warm, g_n_now, g_n_stand, g_n_older);
}

static void span(u16 *xa, u16 *xb, int X0, int Y0, int w, int h)
{
    for (int y = Y0 < 0 ? 0 : Y0; y < Y0 + h; y++) {
        if (xa[y] > (u16)(X0 < 0 ? 0 : X0)) xa[y] = (u16)(X0 < 0 ? 0 : X0);
        if (xb[y] < (u16)(X0 + w)) xb[y] = (u16)(X0 + w);
    }
}

/* --vdp2 gpu (sat_vdp2.c): per line of the picture the dots sat_text_frame reads, [xa, xb) (its items' boxes); their count */
u32 sat_text_spans(u16 *xa, u16 *xb, u32 pw, u32 ph, u32 pox)
{
    const Slot *sl = g_used;
    u32 d = 0;
    for (u32 y = 0; y < ph; y++) xa[y] = (u16)pw, xb[y] = 0;
    for (int i = 0; sl && i < sl->n; i++) {
        const Item *t = &sl->it[i];
        int X0 = t->x0 + (int)pox, Y0 = t->y0, w = t->w, h = t->y1 - t->y0 + 1;
        if (!(X0 < 0 || Y0 < 0 || X0 + w > (int)pw || Y0 + h > (int)ph)) span(xa, xb, X0, Y0, w, h);
    }
    for (int i = 0; i < sat_text_v2_n; i++) {
        const SatTextV2Item *t = &sat_text_v2_it[i];
        if (!(t->x + t->w > (int)pw || t->y + t->h > (int)ph)) span(xa, xb, t->x, t->y, t->w, t->h);
    }
    for (u32 y = 0; y < ph; y++)
        if (xb[y] > xa[y]) d += xb[y] - xa[y];
        else xa[y] = xb[y] = 0;
    return d;
}

static int hidden(unsigned i, const PresentOverlay *o)
{
    /* wholly inside only: the original lettering is out of the picture, so an image that reaches past the box stays */
    return i < g_hide_n && o->x >= g_hide[0] && o->x + o->w <= g_hide[0] + g_hide[2] && o->y >= g_hide[1] && o->y + o->h <= g_hide[1] + g_hide[3];
}

void sat_text_post(const u32 *px)
{
    static PresentOverlay keep[OVN];
    const PresentOverlay *o = px == sat_frame ? g_cur : NULL;
    unsigned n = px == sat_frame ? g_cur_n : 0;
    g_posts++;
    for (unsigned i = 0; o && i < n; i++) ((Img *)o[i].img)->last = g_posts; /* PresentImage is an Img's first member */
    if (g_ncache > CACHE / 2 || g_bytes > (size_t)112 << 20) evict(EVICT_STEP); /* a few a post, not all at once */
    if (o == g_cur && g_hide_n) { /* a game's box over the picture: the clearer text under it left out */
        unsigned m = 0;
        for (unsigned i = 0; i < n; i++)
            if (!hidden(i, &o[i])) keep[m++] = o[i];
        o = keep, n = m;
    }
    cpu_present_overlay(o, n);
}

int sat_text_option(const char *arg, const char *value)
{
    if (!value) return 0;
    if (!strcmp(arg, "--clear-text-shot")) g_shot_k = atoi(value) < 0 ? 0 : atoi(value) > 12 ? 12 : atoi(value);
    else if (!strcmp(arg, "--clear-text-stand")) g_stand_every = (u32)atoi(value);
    else if (!strcmp(arg, "--clear-text-steps")) g_steps_older = !strcmp(value, "older");
    else if (!strcmp(arg, "--clear-text-maker")) g_shot_maker = !strcmp(value, "on"); /* a test aid: shots get the play run's thread */
    else if (!strcmp(arg, "--clear-text-log")) g_log = !strncmp(value, "hex", 3) ? 2 : !strcmp(value, "on"), g_log_from = strchr(value, '@') ? (u32)atoi(strchr(value, '@') + 1) : 0;
    else return 0;
    return 2;
}

int sat_text_shots(void) { return g_shot_k > 0 && !g_shot_maker; } /* a --clear-text-maker run's game warms as in play */
int sat_text_shot_k(void) { return g_shot_k; }

/* --clear-text-log ...@N: 1 once, at the first plane scan from vertical blank N (the scan then asks about every cell again,
 * so that picture's lettering is logged whole, where it stands) */
int sat_text_v2_relog(void)
{
    static int done;
    if (!g_log || done || sat_vblank_count() < g_log_from) return 0;
    return done = 1;
}

/* --clear-text-log: a plane's cell or block the game was asked about, once (hex: its texels to clear_text_tex.bin, "CTV2") */
void sat_text_v2_log(const SatTextCells *c, int tag, u64 key, int x, int y)
{
    int bytes = c->tw * c->th * (c->cc == 0 ? 4 : c->cc == 1 ? 8 : c->cc <= 3 ? 16 : 32) / 8;
    if (!g_log || g_logged >= 6000 || sat_vblank_count() < g_log_from) return;
    g_logged++;
    port_log("clear text: vb %u %s layer %d cc %d cell %d %dx%d char %05x pal %02x at %d,%d asked %d key %016llx\n", sat_vblank_count(),
             tag ? "TEXT" : "----", c->layer, c->cc, c->cs, c->n, c->rows, c->charnum, c->pal, x, y, c->tag, (unsigned long long)key);
    if (g_log == 2 && g_tex_out < (8u << 20)) {
        FILE *f = fopen("clear_text_tex.bin", "ab");
        int hd[13] = {(int)sat_vblank_count(), c->layer, c->cc, c->cs, c->n, c->rows, c->tag, tag, (int)c->charnum, (int)c->pal, x, y, bytes};
        if (f) fwrite("CTV2", 1, 4, f), fwrite(&key, 8, 1, f), fwrite(hd, 4, 13, f), fwrite(c->tex, 1, (size_t)bytes, f), fclose(f), g_tex_out += (u32)bytes + 64u;
    }
}

/* a dump at k times: the picture scaled up dot for dot, its images drawn over it (premultiplied) */
void sat_text_png(const char *path, const u32 *px, u32 w, u32 h)
{
    u32 k = (u32)g_shot_k, W = w * k, H = h * k, *big;
    if (!k || w != sat_frame_w || h != sat_frame_h || (big = (u32 *)malloc((size_t)W * H * 4u)) == NULL) return;
    for (u32 y = 0; y < H; y++)
        for (u32 x = 0; x < W; x++) big[y * W + x] = px[(y / k) * w + x / k];
    for (unsigned i = 0; i < g_cur_n; i++) {
        const PresentImage *im = g_cur[i].img;
        if (hidden(i, &g_cur[i])) continue;
        int X = (int)(g_cur[i].x * (float)k), Y = (int)(g_cur[i].y * (float)k);
        for (u32 y = 0; y < im->h; y++)
            for (u32 x = 0; x < im->w; x++) {
                u32 s = im->px[y * im->w + x], a = s >> 24, *d, out = 0;
                if (!a || X + (int)x < 0 || Y + (int)y < 0 || X + (int)x >= (int)W || Y + (int)y >= (int)H) continue;
                d = &big[(u32)(Y + (int)y) * W + (u32)(X + (int)x)];
                for (int c = 0; c < 24; c += 8) {
                    u32 v = (s >> c & 255u) + ((*d >> c & 255u) * (255u - a) + 127u) / 255u;
                    out |= (v > 255u ? 255u : v) << c;
                }
                *d = out;
            }
    }
    if (sat_png_write(path, big, W, H)) port_log("clear text: %s (%ux%u, %u images) at vertical blank %u\n", path, W, H, g_cur_n, sat_vblank_count());
    free(big);
}

/* A game that holds the picture (Dragon Force's Journal, shown while the game waits) posts it again with its own pictures
 * changed: it marks the list before putting them and rewinds to the mark before putting the next set. */
unsigned sat_text_mark(void) { return g_cur_n; }
void sat_text_hide(unsigned below, float x, float y, float w, float h)
{
    g_hide_n = w > 0.0f && h > 0.0f ? below : 0u;
    g_hide[0] = x, g_hide[1] = y, g_hide[2] = w, g_hide[3] = h;
}
void sat_text_rewind(unsigned n)
{
    if (n < g_cur_n) g_cur_n = n;
}
