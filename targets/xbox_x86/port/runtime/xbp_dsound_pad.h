/* Device-side underrun cover. Only the last audible sample crosses the
 * stream lock. The SDL thread never touches guest RAM, voices, the packet
 * queue or the virtual clock. None of this is part of a save. A stall
 * fades that sample to silence. Played PCM is never repeated, since a
 * short loop buzzes and a long one stutters. */
enum { FADE = OUT_RATE / 60, BLEND = OUT_RATE / 100 };
static struct {
    s16 last[2]; /* the last sample put, where a fade starts */
    s16 from[2]; /* the fade under way: its first level */
    u32 late;    /* frames into that fade, FADE: silent, 0: none */
    u32 join;    /* frames left of the crossfade back to live sound */
    int live;    /* sound is due. 0: an intentional rest */
    u64 padded;
    u32 requests, peak_queued;
} reserve;

/* A new stall, even one inside a crossfade, fades from what was heard. */
static void begin_fade(void)
{
    if (reserve.late && !reserve.join) return;
    memcpy(reserve.from, reserve.last, sizeof reserve.from);
    reserve.late = reserve.join = 0;
}

/* The next frame of the fade: squared, so it meets silence with no corner. */
static void fade_frame(s16 *dst)
{
    s64 left = (s64)(FADE - reserve.late);
    for (unsigned c = 0; c < 2; ++c) dst[c] = (s16)(reserve.from[c] * left * left / ((s64)FADE * FADE));
    if (reserve.late < FADE) ++reserve.late;
}

/* The fade, then silence. Called with the stream locked. */
static void fade_pcm(AudioOut *out, u32 frames)
{
    begin_fade();
    while (frames) {
        s16 pad[BLEND * 2];
        u32 n = frames < BLEND ? frames : BLEND;
        for (u32 i = 0; i < n; ++i) fade_frame(pad + i * 2);
        audio_out_put(out, pad, n * 4);
        frames -= n;
    }
}

static void pad_pcm(AudioOut *out, u32 frames)
{
    reserve.padded += frames;
    fade_pcm(out, frames);
}

static void need_pcm(void *user, AudioOut *out, u32 bytes)
{
    (void)user;
    if (!reserve.live) return; /* an intentional rest */
    ++reserve.requests;
    pad_pcm(out, (bytes + 3) / 4 + BLEND);
}

/* Called with the stream locked and frames > 0. Crossfade from the fade (or
 * its silence) into live sound, over as many blocks as that takes, without
 * changing the captured PCM or advancing a guest voice twice. */
static void put_pcm(u32 frames)
{
    if (reserve.late && !reserve.join) reserve.join = BLEND;
    for (u32 i = 0; i < frames && reserve.join; ++i) {
        s16 tail[2];
        s32 old = (s32)--reserve.join, now = (s32)BLEND - old;
        fade_frame(tail);
        for (unsigned c = 0; c < 2; ++c)
            s_pcm[i * 2 + c] = (s16)((tail[c] * old + s_pcm[i * 2 + c] * now) / (s32)BLEND);
    }
    if (!reserve.join) reserve.late = 0;
    memcpy(reserve.last, s_pcm + (frames - 1) * 2, sizeof reserve.last);
    reserve.live = 1;
    audio_out_put(s_out, s_pcm, frames * 4);
}

/* The sound ended by itself: what comes next starts at its own level. */
static void rest_pcm(void)
{
    if (!s_out) return;
    audio_out_lock(s_out, 1);
    reserve.late = reserve.join = 0;
    reserve.live = 0;
    audio_out_rest(s_out);
    audio_out_lock(s_out, 0);
}

/* The sound is cut mid-way on purpose (a save, a load, a host pause). End
 * what is queued on a fade, or drop it, and let live sound fade back in. */
static void cut_pcm(int clear)
{
    if (!s_out) return;
    audio_out_lock(s_out, 1);
    if (clear) audio_out_clear(s_out);
    else {
        if (reserve.live) fade_pcm(s_out, FADE);
        audio_out_rest(s_out);
    }
    memset(reserve.from, 0, sizeof reserve.from);
    reserve.late = FADE;
    reserve.join = 0;
    reserve.live = 0;
    audio_out_lock(s_out, 0);
}

static void open_pcm(void)
{
    char driver[16];
    int dummy = GetEnvironmentVariableA("SDL_AUDIO_DRIVER", driver, sizeof driver) == 5 && !strcmp(driver, "dummy");
    if (g_gfx.headless && !dummy) return;
    s_out = audio_out_open(OUT_RATE);
    if (!s_out) return;
    audio_out_pull(s_out, need_pcm, NULL);
    audio_out_start(s_out);
}

static void report_pcm(void)
{
    if (!s_out) return;
    audio_out_lock(s_out, 1);
    u64 frames = reserve.padded;
    u32 requests = reserve.requests, peak = reserve.peak_queued;
    audio_out_lock(s_out, 0);
    port_log("dsound pad: %u requests, %.1f ms of fade and silence supplied, peak queue %.1f ms, trim %.4f%%\n",
             requests, (double)frames * 1000.0 / OUT_RATE, (double)peak * 1000.0 / OUT_RATE, 100.0 * audio_out_trim(s_out));
}

/* A pump may deliver as little as 5 ms, less than one device callback. Start
 * a new sound with a bounded lead, then steer against device clock drift.
 * Never drop an entire chunk just because its tail crosses the latency cap. */
static void queue_pcm(u32 n)
{
    static const s16 silence[NET_TARGET * 2u] = {0};
    /* Steer the lead AFTER submission, just as we prime it. Otherwise
     * one full tick looks like a persistent device clock deficit. */
    static u32 hold;
    if (!s_live) hold = 0;
    if (n >= OUT_RATE / 40u) hold = OUT_RATE;
    else hold = hold > n ? hold - n : 0;
    int slow = xbp_net_active() || hold;
    u32 target = slow ? NET_TARGET : QUEUE_TARGET;
    u32 limit = target + (slow ? CHUNK : CHUNK / 2u);
    audio_out_lock(s_out, 1);
    u32 queued = audio_out_queued(s_out) / 4u;
    /* A crossfade already under way is live sound: never pad inside it. */
    int stalled = reserve.live && reserve.late && !reserve.join;
    u32 requests = stalled ? reserve.requests : 0;
    /* Restore the lead with silence. After an underrun that is the rest of
     * its fade first, avoiding a second hard edge. */
    if ((!s_live || stalled) && queued + n < target) {
        u32 lead = target - queued - n;
        if (stalled) pad_pcm(s_out, lead);
        else audio_out_put(s_out, silence, lead * 4u);
        queued = target - n;
    }
    u32 room = queued < limit ? limit - queued : 0;
    u32 take = n < room ? n : room;
    audio_out_steer(s_out, queued + take, target);
    if (take) put_pcm(take);
    if (queued + take > reserve.peak_queued) reserve.peak_queued = queued + take;
    audio_out_lock(s_out, 0);
    if (requests && xbp_trace_files())
        port_log("dsound: underrun fills %u at %u\n", requests, xbp_frame_number());
    s_heard += take;
    s_dropped += n - take;
}
