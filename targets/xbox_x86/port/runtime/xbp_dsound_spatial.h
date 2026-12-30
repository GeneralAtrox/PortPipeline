/* Spatial parameters use the Xbox left-handed coordinate system. Keep a
 * pending copy per object so IMMEDIATE never publishes other deferred fields.
 * Nearest existing: xbp_dsound_mix.c consumes this stereo projection. */
typedef struct XdsListener {
    XdsVector pos, vel, front, top;
    f32 rolloff, doppler, distance, wet, feedback;
} XdsListener;

#define LISTENER_INIT {{0}, {0}, {0, 0, 1}, {0, 1, 0}, 1, 1, 1, 0, 0}
static XdsListener listener = LISTENER_INIT, pending = LISTENER_INIT;
static u32 device_refs, effects_desc;
static f32 delay[2048][2];
static u32 delay_at;

static f32 as_float(u32 bits)
{
    f32 x;
    memcpy(&x, &bits, sizeof x);
    return isfinite(x) ? x : 0.0f;
}

static XdsVector vector_at(u32 addr)
{
    XdsVector v = {as_float(rd32(addr)), as_float(rd32(addr + 4)), as_float(rd32(addr + 8))};
    return v;
}

static f32 dot(XdsVector a, XdsVector b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static XdsVector scale_vec(XdsVector a, f32 k)
{
    XdsVector v = {a.x * k, a.y * k, a.z * k};
    return v;
}

static f32 clampf32(f32 x, f32 lo, f32 hi) { return fminf(hi, fmaxf(lo, x)); }

/* SetVolume's hundredths of a decibel (0 loudest, -10000 silent) as a gain */
static f32 volume(u32 l)
{
    s32 db = (s32)l;
    if (db >= 0) return 1.0f;
    return db <= -10000 ? 0.0f : powf(10.0f, (f32)db / 2000.0f);
}

/* Voice headroom is in hundredths of a dB. The SDK reserves 6 dB on
 * ordinary 2D voices and none on spatial voices or submix destinations. */
static void voice_flags(XdsVoice *v, u32 flags)
{
    v->spatial = (flags & 0x10u) != 0;
    v->mute_at_max = (flags & 0x20000u) != 0;
    v->headroom = v->spatial || (flags & 0x82000u) ? 1.0f : volume((u32)-600);
}

/* Stereo fold-down. A direct speaker and its rear copy are one signal.
 * The Xbox I3DL2 send is independent of the dry speaker levels. */
static f32 bin_gain[32] = {
    .5f,.5f,.5f,.5f,.5f,.5f,.5f,.5f, .5f,.5f,.5f,.5f,.5f,.5f,.5f,.5f,
    .5f,.5f,.5f,.5f,.5f,.5f,.5f,.5f, .5f,.5f,.5f,.5f,.5f,.5f,.5f,.5f
};

static void mix_bins(XdsVoice *v, u32 bins)
{
    u32 count = bins ? rd32(bins) : 0, p = bins ? rd32(bins + 4) : 0;
    if (count > 32 || (count && !xbp_ram(p, count * 8))) return;
    memset(v->speaker, 0, sizeof v->speaker);
    v->send = 0;
    if (!count) v->speaker[0] = v->speaker[1] = 1;
    for (u32 i = 0; i < count; i++, p += 8) {
        u32 bin = rd32(p);
        f32 level = volume(rd32(p + 4));
        if (bin < 6) v->speaker[bin] = level;
        if (bin == 12) v->send = level;
    }
}

#define APPLY(field, value, mode) do { next->field = (value); if (!(mode)) now->field = next->field; } while (0)
#include "xbp_dsound_ops.h"
static int source_op(XdsVoice *v, XdsOp name, XbCpu *c, u32 *ret)
{
    XdsSource *next = &v->pending, *now = &v->current;
    if (name == DS_SetPosition) APPLY(pos, vector_at(c->esp + 8), A(4));
    else if (name == DS_SetVelocity) APPLY(vel, vector_at(c->esp + 8), A(4));
    else if (name == DS_SetMinDistance) APPLY(minimum, fmaxf(0.0001f, as_float(A(1))), A(2));
    else if (name == DS_SetMaxDistance) APPLY(maximum, fmaxf(0.0001f, as_float(A(1))), A(2));
    else if (name == DS_SetRolloffCurve) {
        XdsCurve curve = {0};
        u32 p = A(1), n = A(2);
        if (n > _countof(curve.points) || (n && !xbp_ram(p, n * 4))) {
            *ret = 0x80070057u;
            return 1;
        }
        curve.count = n;
        for (u32 i = 0; i < n; ++i)
            curve.points[i] = clampf32(as_float(rd32(p + 4*i)), 0, 1);
        APPLY(curve, curve, A(3));
    } else if (name == DS_SetI3DL2Source) {
        /* Stereo approximation of the dry and room paths. Keep their
         * gains independent of mix-bin routing and listener properties. */
        u32 p = A(1);
        if (!xbp_ram(p, 36)) { *ret = 0x80070057u; return 1; }
        f32 direct = clampf32((f32)(s32)rd32(p), -10000, 1000);
        f32 room = clampf32((f32)(s32)rd32(p + 8), -10000, 1000);
        APPLY(direct, powf(10, direct / 2000), A(2));
        APPLY(room, powf(10, room / 2000), A(2));
        APPLY(room_rolloff, clampf32(as_float(rd32(p + 16)), 0, 10), A(2));
    }
    else if (name == DS_SetMode) {
        /* (this, mode, apply): DS3DMODE_NORMAL, HEADRELATIVE or DISABLE. */
        if (A(1) > 2u) *ret = 0x80070057u;
        else APPLY(mode, A(1), A(2));
    }
    else if (name == DS_SetConeOrientation) APPLY(axis, vector_at(c->esp + 8), A(4));
    else if (name == DS_SetConeOutsideVolume) APPLY(outside, volume(A(1)), A(2));
    else if (name == DS_SetConeAngles) {
        APPLY(inside_angle, A(1), A(3));
        APPLY(outside_angle, A(2), A(3));
    } else return 0;
    return 1;
}

static int listener_op(XdsOp name, XbCpu *c, u32 *ret)
{
    XdsListener *next = &pending, *now = &listener;
    if (name == DS_SetMixBinHeadroom) {
        /* Mix-bin headroom is a bit shift, distinct from voice headroom. */
        if (A(1) >= _countof(bin_gain) || A(2) > 7u) *ret = 0x80070057u;
        else bin_gain[A(1)] = 1.0f / (f32)(1u << A(2));
    } else if (name == DS_GetSpeakerConfig) {
        if (!A(1)) *ret = 0x80070057u;
        else wr32(A(1), 0); /* Xbox stereo, no encoded output */
    } else if (name == DS_SetPosition) APPLY(pos, vector_at(c->esp + 8), A(4));
    else if (name == DS_SetVelocity) APPLY(vel, vector_at(c->esp + 8), A(4));
    else if (name == DS_SetOrientation) {
        APPLY(front, vector_at(c->esp + 8), A(7));
        APPLY(top, vector_at(c->esp + 20), A(7));
    } else if (name == DS_SetRolloffFactor) APPLY(rolloff, as_float(A(1)), A(2));
    else if (name == DS_SetDopplerFactor) APPLY(doppler, as_float(A(1)), A(2));
    else if (name == DS_SetDistanceFactor) APPLY(distance, as_float(A(1)), A(2));
    else if (name == DS_CommitDeferredSettings) {
        listener = pending;
        xds_commit();
    } else if (name == DS_AddRef) *ret = ++device_refs;
    else if (name == DS_Release) *ret = device_refs ? --device_refs : 0;
    else if (name == DS_DownloadEffectsImage) {
        /* Only the standard environment send is implemented. Expose no
         * programmable DSP maps: do not return a host pointer as an FX map. */
        if (!A(2) || !xbp_ram(A(1), A(2))) { *ret = 0x80070057u; return 1; }
        if (!effects_desc) effects_desc = block(32);
        if (A(4)) wr32(A(4), effects_desc);
        memset(delay, 0, sizeof delay);
        delay_at = 0;
    } else if (name == DS_SetI3DL2Listener) {
        u32 p = A(1);
        if (!xbp_ram(p, 36)) { *ret = 0x80070057u; return 1; }
        f32 decay = clampf32(as_float(rd32(p + 12)), 0.1f, 20.0f);
        f32 db = (f32)(s32)rd32(p) + (f32)(s32)rd32(p + 28);
        APPLY(wet, powf(10.0f, clampf32(db, -10000, 0) / 2000.0f), A(2));
        APPLY(feedback, powf(0.001f, 2048.0f / (48000.0f * decay)), A(2));
    } else return 0;
    return 1;
}
#undef APPLY

static inline int source_call(XdsVoice *v, const char *name, XbCpu *c, u32 *ret)
{
    return source_op(v, xds_identify(name), c, ret);
}

static inline int listener_call(const char *name, XbCpu *c, u32 *ret)
{
    return listener_op(xds_identify(name), c, ret);
}

static f32 distance_gain(const XdsSource *s, f32 range)
{
    f32 delta = fmaxf(0, range - s->minimum);
    if (!s->curve.count || s->maximum <= s->minimum)
        return s->minimum / (s->minimum + fmaxf(0, listener.rolloff) * delta);
    /* Unity at minimum distance is implicit. The last point is at max. */
    f32 index = delta / (s->maximum - s->minimum) * (f32)s->curve.count;
    u32 i = (u32)index;
    if (i >= s->curve.count) return s->curve.points[s->curve.count - 1];
    f32 start = i ? s->curve.points[i - 1] : 1;
    return start + (s->curve.points[i] - start) * (index - (f32)i);
}

u32 xds_rate(const XdsVoice *v, f32 *left, f32 *right, f32 *send)
{
    const XdsSource *s = &v->current;
    u32 rate = v->freq ? v->freq : v->rate;
    /* Apply device headroom before folding down. Changes affect live voices. */
    const f32 *speakers = v->speaker;
    f32 centre = fmaxf(speakers[2] * bin_gain[2], speakers[3] * bin_gain[3]) * 0.707107f;
    *left = fmaxf(centre, fmaxf(speakers[0] * bin_gain[0], speakers[4] * bin_gain[4])) * s->direct;
    *right = fmaxf(centre, fmaxf(speakers[1] * bin_gain[1], speakers[5] * bin_gain[5])) * s->direct;
    *send = v->send * bin_gain[12] * s->room;
    if (!v->spatial || s->mode == 2u) return rate; /* DS3DMODE_DISABLE: the dry mix, unprocessed */
    /* DS3DMODE_HEADRELATIVE: the position is relative to a listener at the origin, facing +z, not moving. */
    XdsListener at_head = listener; /* rolloff, doppler and distance factors stay the device's */
    at_head.pos = at_head.vel = (XdsVector){0, 0, 0}, at_head.front = (XdsVector){0, 0, 1}, at_head.top = (XdsVector){0, 1, 0};
    const XdsListener *l = s->mode == 1u ? &at_head : &listener;
    XdsVector d = {s->pos.x - l->pos.x, s->pos.y - l->pos.y, s->pos.z - l->pos.z};
    f32 dist = sqrtf(dot(d, d));
    if (!(dist > 0) || !isfinite(dist)) return rate;
    d = scale_vec(d, 1.0f / dist);
    XdsVector a = l->top, b = l->front;
    XdsVector axis = {a.y*b.z - a.z*b.y, a.z*b.x - a.x*b.z, a.x*b.y - a.y*b.x};
    f32 pan = clampf32(dot(d, axis) / fmaxf(1.e-8f, sqrtf(dot(axis, axis))), -1, 1);
    f32 range = s->maximum > 0 ? fminf(dist, s->maximum) : dist;
    f32 atten = distance_gain(s, range);
    if (v->mute_at_max && s->maximum > 0 && dist >= s->maximum) *left = *right = *send = 0;
    *send *= s->minimum / (s->minimum + s->room_rolloff * fmaxf(0, range - s->minimum));
    if (s->inside_angle < 360 && s->outside < 1.0f) {
        f32 cos_angle = -dot(d, s->axis) / fmaxf(1.e-8f, sqrtf(dot(s->axis, s->axis)));
        f32 angle = acosf(clampf32(cos_angle, -1, 1)) * 114.59156f;
        f32 width = fmaxf(1, (f32)s->outside_angle - (f32)s->inside_angle);
        atten *= 1 - (1 - s->outside) * clampf32((angle - (f32)s->inside_angle) / width, 0, 1);
    }
    *left *= atten * sqrtf(1 - fmaxf(0, pan));
    *right *= atten * sqrtf(1 + fminf(0, pan));
    f32 factor = listener.distance * listener.doppler;
    f32 ratio = (343 + factor * dot(l->vel, d)) / fmaxf(1, 343 + factor * dot(s->vel, d));
    return (u32)clampf32((f32)rate * clampf32(ratio, 0.25f, 4) + 0.5f, 1, 192000);
}

#include <emmintrin.h>
/* A stereo feedback delay approximates the room tail. No custom DSP execution. */
void xds_room(s32 *pair, const s32 *send)
{
    if (!effects_desc || !listener.wet) return;
    __m128 echo = _mm_castsi128_ps(_mm_loadl_epi64((const __m128i *)delay[delay_at]));
    __m128 input = _mm_cvtepi32_ps(_mm_loadl_epi64((const __m128i *)send));
    __m128 out = _mm_add_ps(input, _mm_mul_ps(echo, _mm_set1_ps(listener.feedback)));
    out = _mm_max_ps(_mm_set1_ps(-131072), _mm_min_ps(_mm_set1_ps(131072), out));
    _mm_storel_epi64((__m128i *)delay[delay_at], _mm_castps_si128(out));
    __m128i wet = _mm_cvttps_epi32(_mm_mul_ps(echo, _mm_set1_ps(listener.wet)));
    _mm_storel_epi64((__m128i *)pair, _mm_add_epi32(_mm_loadl_epi64((const __m128i *)pair), wet));
    delay_at = (delay_at + 1) % 2048;
}

void rw_listener(RwState *s)
{
    RW(bin_gain); RW(listener); RW(pending); RW(device_refs); RW(effects_desc); RW(delay); RW(delay_at);
}
