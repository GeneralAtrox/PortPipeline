/* DirectSound's buffers as voices (xbp_dsound.h): each playing buffer moves on by the machine's clock (xbp_now_ms,
 * which fast forward and Game speed scale), and its samples - 8- or 16-bit PCM or Xbox ADPCM (IMA, 64 samples in 36
 * bytes a channel), mono or stereo, at its own rate or SetFrequency's - are resampled to 48 kHz stereo, scaled by
 * SetVolume and summed into the base's sound output (audio_out.h). The play cursor is where the voice is, so a title
 * that waits on it (a movie's clock, a streaming loop refilling behind it) sees the console's pace. A voice not
 * looping stops at its end and goes back to the start; a looping one goes round its loop region. The device history
 * covers wall-clock stalls. Never race through guest voices to play that time a second time.
 * Windowless runs open no device unless explicitly testing SDL's dummy driver.
 *
 * Nearest existing: port/saturn/sat_audio.c (a console's mix put to the base's output). */
#include <windows.h>
#include <string.h>
#include "xbp_dsound.h"
#include "xbp_net.h"
#include "xbp_rewind_internal.h"
#include "audio_out.h"
#include "audio_stems.h"
#include "present.h"
#include "qa_export.h"
#define OUT_RATE 48000u
#define CHUNK 2400u                    /* frames mixed at a time: 50 ms */
#define QUEUE_MAX (QUEUE_TARGET + OUT_RATE / 40u) /* room for the next tick and device jitter */
#define QUEUE_TARGET (OUT_RATE / 20u)   /* three display ticks of scheduling margin */

void rw_listener(RwState *s);
void rw_streams(RwState *s);
static XdsVoice s_v[XDS_VOICES];
static AudioOut *s_out;
static FILE *s_pcm_file;
static int s_opened, s_live;
static u64 s_t0, s_done, s_heard, s_dropped, s_loud, s_plays, s_mixed;
static u32 s_peak, s_made, s_full;
static s32 s_acc[CHUNK * 2u], s_send[CHUNK * 2u];
static s16 s_pcm[CHUNK * 2u];

#include "xbp_dsound_pad.h"

static int stream, spatial, flat, effects;

void xds_stems_begin(void)
{
    audio_stems_begin();
    stream = audio_stem_register("dsound_stream", "Streaming audio", AUDIO_ADVANCED);
    spatial = audio_stem_register("dsound_3d", "Positional sounds", AUDIO_ADVANCED);
    flat = audio_stem_register("dsound_2d", "Non-positional clips", AUDIO_ADVANCED);
    effects = audio_stem_register("dsound_fx", "One-shot effects", AUDIO_ADVANCED);
}

int xds_pcm_open(const char *path)
{
    return !fopen_s(&s_pcm_file, path, "wb");
}

static void capture_pcm(u32 frames)
{
    if (qa_audio_on) qa_export_pcm(s_pcm, frames, OUT_RATE);
    if (s_pcm_file && fwrite(s_pcm, sizeof(s16) * 2u, frames, s_pcm_file) != frames)
        xbp_stop("audio_capture", "could not write mixed PCM", frames);
}

static const s16 k_step[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,    31,    34,    37,
    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,   130,   143,   157,   173,   190,   209,
    230,   253,   279,   307,   337,   371,   408,   449,   494,   544,   598,   658,   724,   796,   876,   963,   1060,  1166,
    1282,  1411,  1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,
    7132,  7845,  8630,  9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
static const s8 k_index[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

XdsVoice *xds_voice(u32 obj)
{
    for (u32 at = 0; at < 2u && obj; at++, obj += 0x1Cu)
        if (rd32(obj + 0x80u) == XDS_MAGIC) {
            u32 i = rd32(obj + 0x84u);
            return i && i <= XDS_VOICES && s_v[i - 1u].obj == obj ? &s_v[i - 1u] : NULL;
        }
    return NULL;
}

void xds_format(XdsVoice *v, u32 wfx)
{
    v->tag = 1u, v->ch = 2u, v->bits = 16u, v->rate = 48000u; /* no format: the APU's own */
    if (wfx) v->tag = rd16(wfx), v->ch = rd16(wfx + 2u), v->rate = rd32(wfx + 4u), v->bits = rd16(wfx + 14u);
    if (v->ch < 1u || v->ch > 8u) v->ch = 2u;
    if (v->bits != 8u) v->bits = 16u;
    if (v->rate < 1000u || v->rate > 192000u) v->rate = 48000u;
    v->align = v->tag == 0x69u ? 36u * v->ch : v->ch * v->bits / 8u;
    v->blk_at = 0;
}

XdsVoice *xds_voice_new(u32 obj, u32 wfx, u32 data, u32 size)
{
    for (u32 i = 0; i < XDS_VOICES; i++)
        if (!s_v[i].obj) {
            XdsVoice *v = &s_v[i];
            memset(v, 0, sizeof *v);
            v->obj = obj, v->data = data, v->size = size, v->ref = 1u, v->gain = 1.0f;
            v->speaker[0] = v->speaker[1] = v->headroom = 1.0f;
            v->pending.minimum = v->pending.outside = 1.0f;
            v->pending.direct = v->pending.room = 1.0f;
            v->pending.inside_angle = v->pending.outside_angle = 360;
            v->pending.axis.z = 1.0f;
            v->current = v->pending;
            xds_format(v, wfx);
            wr32(obj + 0x84u, i + 1u);
            s_made++;
            return v;
        }
    if (!s_full++) port_log("dsound: more than %u buffers at once; the rest are silent\n", XDS_VOICES);
    return NULL;
}

void xds_commit(void)
{
    for (u32 i = 0; i < XDS_VOICES; i++)
        if (s_v[i].obj) s_v[i].current = s_v[i].pending;
}

void xds_voice_free(XdsVoice *v)
{
    wr32(v->obj + 0x84u, 0);
    memset(v, 0, sizeof *v);
}

static u32 frames(const XdsVoice *v)
{
    return v->tag == 0x69u ? v->size / v->align * 64u : v->size / v->align;
}

static u32 frame_bytes(const XdsVoice *v, u32 f) { return v->tag == 0x69u ? f / 64u * v->align : f * v->align; }
static u32 bytes_frame(const XdsVoice *v, u32 b) { return v->tag == 0x69u ? b / v->align * 64u : b / v->align; }

void xds_play(XdsVoice *v, int looping)
{
    if (!s_opened) {
        s_opened = 1;
        open_pcm();
        port_log("dsound: sound output %s (48 kHz stereo)\n", s_out             ? "open"
                                                              : g_gfx.headless ? "headless: no sound device"
                                                                               : "NOT open: voices move on silently");
    }
    if (!v->playing) s_plays++;
    v->playing = 1u, v->looping = looping != 0;
}

u32 xds_cursor(const XdsVoice *v)
{
    u32 b = frame_bytes(v, (u32)(v->pos >> 32));
    return b < v->size ? b : 0;
}

u32 xds_write_cursor(const XdsVoice *v)
{
    u32 ahead = frame_bytes(v, (v->freq ? v->freq : v->rate) / 100u + (v->tag == 0x69u ? 64u : 0));
    return v->size ? (xds_cursor(v) + ahead) % v->size : 0;
}

void xds_set_cursor(XdsVoice *v, u32 bytes)
{
    v->pos = (u64)bytes_frame(v, v->size ? bytes % v->size : 0) << 32;
}

/* One Xbox ADPCM block (a channel's 4-byte header, then 4-byte words of 8 nibbles, interleaved by channel) into blk */
static void adpcm_block(XdsVoice *v, const u8 *p)
{
    u32 nch = v->ch < 2u ? v->ch : 2u;
    for (u32 ch = 0; ch < nch; ch++) {
        s32 pred = (s16)(p[4u * ch] | p[4u * ch + 1u] << 8), idx = p[4u * ch + 2u] > 88u ? 88 : p[4u * ch + 2u];
        const u8 *d = p + 4u * v->ch;
        /* The header predictor is frame zero. The last high nibble is padding. */
        v->blk[ch] = (s16)pred;
        for (u32 k = 0; k < 63u; k++) {
            u32 byte = d[(k / 8u * v->ch + ch) * 4u + k % 8u / 2u], nib = (k & 1u) ? byte >> 4 : byte & 15u;
            s32 step = k_step[idx], diff = step >> 3;
            if (nib & 4u) diff += step;
            if (nib & 2u) diff += step >> 1;
            if (nib & 1u) diff += step >> 2;
            pred += (nib & 8u) ? -diff : diff;
            pred = pred < -32768 ? -32768 : pred > 32767 ? 32767 : pred;
            idx += k_index[nib & 7u];
            idx = idx < 0 ? 0 : idx > 88 ? 88 : idx;
            v->blk[(k + 1u) * 2u + ch] = (s16)pred;
        }
    }
    for (u32 k = 0; nch == 1u && k < 64u; k++) v->blk[k * 2u + 1u] = v->blk[k * 2u];
}

static void frame_at(XdsVoice *v, const u8 *p, u32 f, s32 *l, s32 *r)
{
    s16 a, b;
    if (v->tag == 0x69u) {
        if (v->blk_at != f / 64u + 1u) adpcm_block(v, p + (size_t)(f / 64u) * v->align), v->blk_at = f / 64u + 1u;
        *l = v->blk[f % 64u * 2u], *r = v->blk[f % 64u * 2u + 1u];
        return;
    }
    p += (size_t)f * v->align;
    if (v->bits == 8u) {
        *l = ((s32)p[0] - 128) * 256, *r = v->ch > 1u ? ((s32)p[1] - 128) * 256 : *l;
        return;
    }
    memcpy(&a, p, 2), b = a;
    if (v->ch > 1u) memcpy(&b, p + 2, 2);
    *l = a, *r = b;
}

/* DirectSound supplies no dialogue or song tags. Classify a continuously
 * refilled loop by its channel layout. Non-spatial, voice-rate mono clips
 * of at least a second are likely speech. Positional sounds stay on SFX.
 * One-shot effects can be adjusted independently of looped ambience. */
static f32 stem_gain(const XdsVoice *v, u32 total)
{
    int ring = v->stream || (v->looping && v->partial);
    int speech = v->ch == 1 && (ring || (!v->looping && v->rate <= 24000u && total >= v->rate));
    int bus = v->spatial ? AUDIO_SFX : speech ? AUDIO_VOICES : ring ? AUDIO_MUSIC : AUDIO_SFX;
    f32 gain = audio_stem_gain(AUDIO_MASTER) * audio_stem_gain(bus);
    gain *= audio_stem_gain(ring ? stream : v->spatial ? spatial : flat);
    if (!v->looping && bus == AUDIO_SFX) gain *= audio_stem_gain(effects);
    return gain;
}

static void mix_voice(XdsVoice *v, u32 n)
{
    u32 total = v->align ? frames(v) : 0, ls = bytes_frame(v, v->loop_start), le = total;
    f32 left, right, send;
    u64 step = ((u64)xds_rate(v, &left, &right, &send) << 32) / OUT_RATE;
    const u8 *p = total ? xbp_ram(v->data, v->size) : NULL;
    f32 gain = v->gain * v->headroom * (audio_stems_active() ? stem_gain(v, total) : 1.0f);
    /* Hitz layers stereo PCM arena loops with overlapping mono 3D
     * effects. The latter have no default voice headroom and dominate
     * the rink mix. Reserve 6 dB on these two paths only. Music and
     * commentary use non-spatial ADPCM rings, sometimes refilled by
     * direct memory writes rather than a partial Lock. */
    if (!v->stream && !v->partial && v->rate == 22050 &&
        ((v->spatial && v->ch == 1) || (v->looping && v->tag == 1 && v->ch == 2)) &&
        !strcmp(xbp_game_id, "4D57000B"))
        gain *= 0.5f;
    s32 gl = (s32)(gain * left * 256.0f + 0.5f), gr = (s32)(gain * right * 256.0f + 0.5f), l, r;
    s32 wet = (s32)(gain * send * 256.0f + 0.5f);
    if (v->looping && v->loop_len) le = ls + bytes_frame(v, v->loop_len) < total ? ls + bytes_frame(v, v->loop_len) : total;
    if (ls >= le) ls = 0;
    v->blk_at = 0; /* the title may have written the buffer since */
    for (u32 k = 0; k < n && v->playing; k++, v->pos += step) {
        while (v->stream && v->playing && v->pos >> 32 >= total) {
            v->pos -= (u64)total << 32;
            xds_complete(v, 0);
            total = le = frames(v);
            p = total ? xbp_ram(v->data, v->size) : NULL;
        }
        if (!v->playing) break;
        if (v->pos >> 32 >= (v->looping ? le : total)) {
            if (!v->looping || le <= ls) {
                v->playing = 0, v->pos = 0;
                break;
            }
            v->pos = ((u64)ls << 32) + (v->pos - ((u64)le << 32)) % ((u64)(le - ls) << 32);
        }
        if (!p || !(gl | gr | wet)) continue;
        u32 at = (u32)(v->pos >> 32), fraction = (u32)v->pos >> 16;
        frame_at(v, p, at, &l, &r);
        if (fraction && (at + 1u < le || v->looping)) {
            s32 next_l, next_r;
            frame_at(v, p, at + 1u < le ? at + 1u : ls, &next_l, &next_r);
            l += (s32)((s64)(next_l - l) * fraction / 65536);
            r += (s32)((s64)(next_r - r) * fraction / 65536);
        }
        if (wet) s_send[2u * k] += l * wet / 256, s_send[2u * k + 1u] += r * wet / 256;
        s_acc[2u * k] += l * gl / 256, s_acc[2u * k + 1u] += r * gr / 256;
    }
}

/* Leave quiet signals alone. A linked peak limiter avoids hard clipping when
 * several voices coincide, preserving the stereo image and releasing in 80 ms. */
static f32 s_level = 1.0f;
static void limit_pair(s32 *pair)
{
    s32 l = pair[0] < 0 ? -pair[0] : pair[0], r = pair[1] < 0 ? -pair[1] : pair[1];
    s32 peak = l > r ? l : r;
    s_level += (1.0f - s_level) / (OUT_RATE * 0.08f);
    if ((f32)peak * s_level > 32000.0f) s_level = 32000.0f / (f32)peak;
    pair[0] = (s32)((f32)pair[0] * s_level);
    pair[1] = (s32)((f32)pair[1] * s_level);
}

/* A pump may deliver as little as 5 ms, less than one device callback. Start
 * a new sound with a bounded lead, then steer against device clock drift.
 * Never drop an entire chunk just because its tail crosses the latency cap. */
static void queue_pcm(u32 n)
{
    static const s16 silence[QUEUE_TARGET * 2u] = {0};
    audio_out_lock(s_out, 1);
    u32 queued = audio_out_queued(s_out) / 4u;
    /* On startup or after a history fill, include both the remaining pad
     * and the incoming block in the lead. Keep the crossfade in put_pcm. */
    if ((!s_live || reserve.late) && queued + n < QUEUE_TARGET) {
        audio_out_put(s_out, silence, (QUEUE_TARGET - queued - n) * 4u);
        queued = QUEUE_TARGET - n;
    }
    audio_out_steer(s_out, queued, QUEUE_TARGET);
    u32 room = queued < QUEUE_MAX ? QUEUE_MAX - queued : 0;
    u32 take = n < room ? n : room;
    if (take) put_pcm(take);
    if (queued + take > reserve.peak_queued) reserve.peak_queued = queued + take;
    audio_out_lock(s_out, 0);
    s_heard += take;
    s_dropped += n - take;
}

static void mix(u32 n)
{
    u32 live = 0;
    memset(s_send, 0, sizeof(s32) * 2u * n);
    memset(s_acc, 0, sizeof(s32) * 2u * n);
    for (u32 i = 0; i < XDS_VOICES; i++)
        if (s_v[i].obj && s_v[i].playing) live++, mix_voice(&s_v[i], n);
    if (!xbp_state_loading) s_mixed += n;
    if (!live) {
        if ((s_pcm_file || qa_audio_on) && !xbp_state_loading) {
            memset(s_pcm, 0, sizeof(s16) * 2u * n);
            capture_pcm(n);
        }
        if (s_live) rest_pcm(0);
        s_level = 1.0f;
        s_live = 0;
        return;
    }
    for (u32 k = 0; k < n; k++) {
        u32 loud = 0;
        xds_room(s_acc + 2u * k, s_send + 2u * k);
        limit_pair(s_acc + 2u * k);
        for (u32 c = 0; c < 2u; c++) {
            s32 x = s_acc[2u * k + c];
            s_pcm[2u * k + c] = (s16)x;
            loud = (u32)(x < 0 ? -x : x) > loud ? (u32)(x < 0 ? -x : x) : loud;
        }
        if (xbp_state_loading) continue; /* Advance the limiter without reporting inaudible samples. */
        s_peak = loud > s_peak ? loud : s_peak;
        if (loud > 256u) s_loud++;
    }
    if (xbp_state_loading) return;
    capture_pcm(n);
    if (xbp_net_catching_up()) return; /* replay cursors, prime only when live */
    if (s_out) queue_pcm(n);
    s_live = 1;
}

void xds_pump(void)
{
    u64 now = xbp_now_ms(), due;
    if (!s_t0) {
        s_t0 = now ? now : 1u;
        return;
    }
    if (now < s_t0) return;
    u64 elapsed = (now - s_t0) * (OUT_RATE / 1000u);
    if (elapsed < s_done + OUT_RATE / 200u) return; /* 5 ms at least */
    due = elapsed - s_done;
    s_done = elapsed;
    /* Only one queue's worth can have drained before history took over.
     * Base this on guest time so save-state reconstruction advances the
     * same cursors regardless of SDL callback timing or device presence. */
    if (!xbp_deterministic_clock && due > QUEUE_TARGET) due = QUEUE_TARGET;
    while (due) {
        u32 n = due > CHUNK ? CHUNK : (u32)due;
        mix(n);
        due -= n;
    }
}

void xds_mix_report(void)
{
    if (s_pcm_file) {
        if (fclose(s_pcm_file)) port_log("dsound: PCM capture flush failed\n");
        s_pcm_file = NULL;
    }
    report_pcm();
    u32 missing = 0, gaps = s_out ? audio_out_gaps(s_out, &missing) : 0;
    port_log("dsound mix: %u voices made, %llu plays; %.1f s mixed, %.1f s with sound (peak %u), %.1f s heard, %.1f s not "
             "queued; output %s, %u gaps (%u us)\n", s_made, s_plays, (double)s_mixed / OUT_RATE, (double)s_loud / OUT_RATE, s_peak,
             (double)s_heard / OUT_RATE, (double)s_dropped / OUT_RATE, s_out ? "open" : g_gfx.headless ? "headless: no sound device" : "none", gaps, missing);
}

/* A slot transfer may take longer than the output queue. Treat it as a
 * deliberate pause, then prime from the next mix instead of draining dry. */
void xbp_audio_pause(void)
{
    rest_pcm(0);
    s_live = 0;
}

void rw_audio(RwState *s)
{
    rw_listener(s);
    RW(s_v); rw_streams(s); RW(s_t0); RW(s_done); RW(s_level);
    if (s->load) {
        rest_pcm(1);
        s_live = 0; /* prime the device from the restored cursors */
    }
}

u64 rw_pcm_frames(void) { return s_mixed; }
