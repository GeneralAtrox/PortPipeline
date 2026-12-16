/* Device-side underrun reserve. Only already mixed, audible PCM crosses
 * the stream lock. The SDL thread never touches guest RAM, voices, the
 * packet queue or the virtual clock. The reserve is not part of a save. */
enum { HISTORY = OUT_RATE / 4, BLEND = OUT_RATE / 100 };
static struct {
    s16 pcm[HISTORY][2];
    u32 end, have, phase, late;
    u64 padded;
    u32 requests, peak_queued;
} reserve;

static s32 history_at(u32 back, unsigned channel)
{
    return reserve.pcm[(reserve.end + HISTORY - back) % HISTORY][channel];
}

/* Reflect the last few samples at the first join, then overlap the
 * start and end of the history. Fade a prolonged stall rather than
 * holding a loud effect indefinitely. */
static void extend_pcm(s16 *dst, u32 frames)
{
    u32 blend = reserve.have / 3;
    if (blend > BLEND) blend = BLEND;
    for (u32 i = 0; i < frames; ++i) {
        u32 phase = reserve.phase;
        u32 weight = reserve.late < OUT_RATE * 3 ? OUT_RATE * 3 - reserve.late : 0;
        for (unsigned c = 0; c < 2; ++c) {
            s32 sample = history_at(reserve.have - phase, c);
            if (phase < blend) {
                u32 tail = reserve.late < blend ? phase + 1 : blend - phase;
                sample = (sample * (s32)phase + history_at(tail, c) * (s32)(blend - phase)) / (s32)blend;
            }
            *dst++ = (s16)((s64)sample * weight / (OUT_RATE * 3));
        }
        if (++reserve.phase >= reserve.have - blend) reserve.phase = 0;
        if (weight) ++reserve.late;
    }
}

static void pad_pcm(AudioOut *out, u32 frames)
{
    reserve.padded += frames;
    while (frames) {
        s16 pad[BLEND * 2];
        u32 n = frames < BLEND ? frames : BLEND;
        extend_pcm(pad, n);
        audio_out_put(out, pad, n * 4);
        frames -= n;
    }
}

static void need_pcm(void *user, AudioOut *out, u32 bytes)
{
    (void)user;
    if (!reserve.have) return; /* an intentional rest */
    ++reserve.requests;
    u32 frames = (bytes + 3) / 4 + BLEND;
    pad_pcm(out, frames);
}

/* Called with the stream locked. Crossfade back into the next live block
 * without changing the captured PCM or advancing a guest voice twice. */
static void put_pcm(u32 frames)
{
    if (reserve.late) {
        s16 tail[BLEND * 2];
        u32 n = frames < BLEND ? frames : BLEND;
        extend_pcm(tail, n);
        for (u32 i = 0; i < n * 2; ++i) {
            s32 t = (s32)(i / 2 + 1);
            s_pcm[i] = (s16)((tail[i] * ((s32)n - t) + s_pcm[i] * t) / (s32)n);
        }
    }
    reserve.phase = reserve.late = 0;
    u32 first = HISTORY - reserve.end;
    if (first > frames) first = frames;
    memcpy(reserve.pcm[reserve.end], s_pcm, first * 4);
    if (first < frames) memcpy(reserve.pcm, s_pcm + first * 2, (frames - first) * 4);
    reserve.end = (reserve.end + frames) % HISTORY;
    reserve.have += frames;
    if (reserve.have > HISTORY) reserve.have = HISTORY;
    audio_out_put(s_out, s_pcm, frames * 4);
}

static void rest_pcm(int clear)
{
    if (!s_out) return;
    audio_out_lock(s_out, 1);
    reserve.have = reserve.phase = reserve.late = 0;
    if (clear) audio_out_clear(s_out);
    else audio_out_rest(s_out);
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
    port_log("dsound pad: %u requests, %.1f ms supplied from mixed history, peak queue %.1f ms, trim %.4f%%\n",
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
    u32 requests = reserve.late ? reserve.requests : 0;
    /* Only start in silence. After an underrun continue the existing
     * crossfade until the lead is restored, avoiding a second hard edge. */
    if ((!s_live || reserve.late) && queued + n < target) {
        u32 lead = target - queued - n;
        if (!reserve.have) audio_out_put(s_out, silence, lead * 4u);
        else pad_pcm(s_out, lead);
        queued = target - n;
    }
    u32 room = queued < limit ? limit - queued : 0;
    u32 take = n < room ? n : room;
    audio_out_steer(s_out, queued + take, target);
    if (take) put_pcm(take);
    if (queued + take > reserve.peak_queued) reserve.peak_queued = queued + take;
    audio_out_lock(s_out, 0);
    if (requests && xbp_trace_files())
        port_log("dsound: history fills %u at %u\n", requests, xbp_frame_number());
    s_heard += take;
    s_dropped += n - take;
}
