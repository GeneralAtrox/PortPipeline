/* The AICA voices' sample fetch and mix, included once by aica.c after its Voice and statics (g_ram, g_env, g_env_run,
 * g_end). A voice is mixed AICA_BLOCK output frames at a time into the float accumulators, voice by voice, so each frame
 * still adds the voices in the order 0..63 with the arithmetic of one frame at a time (SSE2's packed single operations
 * round as the scalar ones). Nothing writes a register, the sound RAM or a voice inside a mix: the ARM7 and its timers
 * run up to a slice before the slice's mix (aica_arm.c), so a block never has to end at one. What does end one early is
 * the voice: its end without a loop, and the last frame of its envelope or release. */
#include <emmintrin.h>

#define AICA_BLOCK 16u

static s32 pcm(const Voice *v, u32 i)
{
    if (v->format == AICA_PCM16) {
        u32 a = v->addr + 2u * i;
        return (s16)(g_ram[a & RAM_MASK] | g_ram[(a + 1u) & RAM_MASK] << 8);
    }
    return (s32)(s8)g_ram[(v->addr + i) & RAM_MASK] * 256;
}

static __forceinline void adpcm_nibble(s32 *signal, s32 *quant, u32 n)
{
    static const s32 diff[8] = {1, 3, 5, 7, 9, 11, 13, 15};
    static const s32 scale[8] = {0xe6, 0xe6, 0xe6, 0xe6, 0x133, 0x199, 0x200, 0x266};
    s32 q = *quant, d = q * diff[n & 7u] >> 3, s = *signal + (n & 8u ? -d : d); /* q is 0x7f..0x6000: a shift divides it */
    *signal = s < -32768 ? -32768 : s > 32767 ? 32767 : s;
    q = q * scale[n & 7u] >> 8;
    *quant = q < 0x7f ? 0x7f : q > 0x6000 ? 0x6000 : q;
}

static s32 adpcm_step(Voice *v)
{
    u8 b = g_ram[(v->addr + v->dpos / 2u) & RAM_MASK];
    adpcm_nibble(&v->signal, &v->quant, v->dpos & 1u ? (u32)b >> 4 : b & 15u);
    v->dpos++;
    return v->signal;
}

/* The sample at frame i. ADPCM decodes in order: a jump restarts the decoder from frame 0, except a ring's (the
 * stream form's) wrap to its loop start, where the decoder runs on. A plain loop's wrap gives the same state every
 * time, so the first wrap keeps it: decoding from frame 0 at each wrap was most of the mix in a scene with short loops
 * late in long samples. */
static s32 fetch(Voice *v, u32 i, int wrapped)
{
    if (v->format < AICA_ADPCM) return pcm(v, i);
    if (i != v->dpos) {
        if (wrapped && v->format == AICA_ADPCM_STREAM) {
            v->dpos = i;
        } else if (wrapped && v->loop_kept) {
            v->dpos = i;
            v->signal = v->loop_signal;
            v->quant = v->loop_quant;
        } else {
            v->dpos = 0;
            v->signal = 0;
            v->quant = 0x7f;
            while (v->dpos < i) adpcm_step(v);
        }
    }
    if (wrapped && !v->loop_kept) {
        v->loop_kept = 1;
        v->loop_signal = v->signal;
        v->loop_quant = v->quant;
    }
    return adpcm_step(v);
}

static s32 following(Voice *v)
{
    if (v->pos + 1u < v->end) return fetch(v, v->pos + 1u, 0);
    return v->loop ? fetch(v, v->loop_start, 1) : 0;
}

/* One block's sources: at each output frame the sample and the one after it (low and high half: every sample is 16 bits),
 * and the 16-bit fraction between them. */
typedef struct {
    __declspec(align(16)) u32 pair[AICA_BLOCK], frac[AICA_BLOCK];
} Source;

static u32 pair_of(s32 cur, s32 next) { return ((u32)cur & 0xffffu) | (u32)next << 16; }

/* Any n frames, one source frame at a time: the loop, the end, a wrap round the sound RAM. */
static void source_any(Voice *p, Source *o, u32 n)
{
    for (u32 i = 0; i < n; i++) {
        o->pair[i] = pair_of(p->cur, p->next);
        o->frac[i] = p->frac;
        for (p->frac += p->step; p->frac >= FRAC_ONE && p->playing; p->frac -= FRAC_ONE) {
            if (++p->pos >= p->end) {
                p->looped = 1;
                if (!p->loop) {
                    p->playing = 0;
                    p->pos = p->end;
                    if (p->own_env && g_end) g_end((u32)(p - g_voice));
                    break;
                }
                p->pos = p->loop_start;
            }
            p->cur = p->next;
            p->next = following(p);
        }
    }
}

#define WINDOW 80u /* the source frames a block reads at a step up to about 4.8 */

/* n frames that pass moved source frames (WINDOW - 2 at most) and no end, from sound RAM that does not wrap: the frames
 * from pos on, then each output frame's pair of them. The first two stay as they were read (p->cur, p->next): the game
 * may have written over them since. */
static void source_plain(Voice *p, Source *o, u32 n, u32 moved)
{
    s16 w[WINDOW + 8u]; /* 8 more: the packed copies write whole vectors */
    u32 at = p->frac, step = p->step;
    if (p->format == AICA_PCM16) {
        const u8 *from = g_ram + p->addr + 2u * p->pos;
        u32 k = 2u;
        for (; k + 8u <= moved + 2u; k += 8u) _mm_storeu_si128((__m128i *)(w + k), _mm_loadu_si128((const __m128i *)(from + 2u * k)));
        for (; k < moved + 2u; k++) w[k] = (s16)(from[2u * k] | from[2u * k + 1u] << 8);
    } else if (p->format == AICA_PCM8) {
        const u8 *from = g_ram + p->addr + p->pos;
        for (u32 k = 2u; k < moved + 2u; k++) w[k] = (s16)((u32)from[k] << 8);
    } else {
        const u8 *from = g_ram + p->addr;
        u32 dpos = p->dpos;
        s32 signal = p->signal, quant = p->quant;
        for (u32 k = 2u; k < moved + 2u; k++, dpos++) {
            adpcm_nibble(&signal, &quant, (u32)from[dpos >> 1] >> ((dpos & 1u) << 2) & 15u);
            w[k] = (s16)signal;
        }
        p->dpos = dpos;
        p->signal = signal;
        p->quant = quant;
    }
    w[0] = (s16)p->cur;
    w[1] = (s16)p->next;
    for (u32 i = 0; i < n; i++, at += step) {
        memcpy(&o->pair[i], w + (at >> 16), 4);
        o->frac[i] = at & 0xffffu;
    }
    p->pos += moved;
    p->frac = at & 0xffffu;
    p->cur = w[moved];
    p->next = w[moved + 1u];
}

/* The next n frames' sources (n <= AICA_BLOCK, none past the voice's end), moving the voice on. */
static void source(Voice *p, Source *o, u32 n)
{
    u64 moved = ((u64)p->step * n + p->frac) >> 16, last = p->pos + moved + 1u; /* the furthest frame read */
    u64 bytes = p->format == AICA_PCM16 ? 2u * last + 2u : p->format == AICA_PCM8 ? last + 1u : last / 2u + 1u;
    if (moved <= WINDOW - 2u && last < p->end && p->addr + bytes <= AICA_RAM_SIZE &&
        (p->format < AICA_ADPCM || p->dpos == p->pos + 2u))
        source_plain(p, o, n, (u32)moved);
    else source_any(p, o, n);
}

/* The output frames from here to the voice's last, n at most: all of them unless it ends without a loop. */
static u32 frames_left(const Voice *p, u32 n)
{
    u64 to_end = ((u64)(p->end > p->pos ? p->end - p->pos : 1u) << 16) - p->frac;
    if (p->loop || (u64)p->step * n < to_end) return n;
    return (u32)((to_end + p->step - 1u) / p->step);
}

/* acc[2 * i], acc[2 * i + 1] += the frame i's sample * scale[i] (if any) * stem (unless 1) * l[i], r[i]. */
static void add_block(float *acc, const Source *o, const float *scale, float stem, const float *l, const float *r, u32 n)
{
    __declspec(align(16)) float both[2u * AICA_BLOCK];
    const __m128 unit = _mm_set1_ps(1.0f / FRAC_ONE), stems = _mm_set1_ps(stem);
    const __m128i rises = _mm_set1_epi32(0x0001ffff); /* the pair's high half less its low one */
    int whole = n == AICA_BLOCK;
    float *to = whole ? acc : both;
    for (u32 i = 0; i < n; i += 4u) {
        __m128i pair = _mm_load_si128((const __m128i *)(o->pair + i));
        __m128 cur = _mm_cvtepi32_ps(_mm_srai_epi32(_mm_slli_epi32(pair, 16), 16));
        __m128 rise = _mm_cvtepi32_ps(_mm_madd_epi16(pair, rises));
        __m128 frac = _mm_cvtepi32_ps(_mm_load_si128((const __m128i *)(o->frac + i)));
        __m128 s = _mm_add_ps(cur, _mm_mul_ps(_mm_mul_ps(rise, frac), unit));
        if (scale) s = _mm_mul_ps(s, _mm_load_ps(scale + i));
        if (stem != 1.0f) s = _mm_mul_ps(s, stems);
        __m128 left = _mm_mul_ps(s, _mm_load_ps(l + i)), right = _mm_mul_ps(s, _mm_load_ps(r + i));
        __m128 a = _mm_unpacklo_ps(left, right), b = _mm_unpackhi_ps(left, right);
        if (whole) a = _mm_add_ps(_mm_loadu_ps(acc + 2u * i), a), b = _mm_add_ps(_mm_loadu_ps(acc + 2u * i + 4u), b);
        _mm_storeu_ps(to + 2u * i, a);
        _mm_storeu_ps(to + 2u * i + 4u, b);
    }
    for (u32 i = 0; !whole && i < 2u * n; i++) acc[i] += both[i];
}

/* Up to AICA_BLOCK frames of a playing voice into acc. */
static void aica_mix_block(Voice *p, float *acc, u32 n)
{
    __declspec(align(16)) float l[AICA_BLOCK], r[AICA_BLOCK], fall[AICA_BLOCK];
    Source o;
    int ends = 0, fading = !p->own_env && p->release, heard = 1;
    n = frames_left(p, n);
    if (n < AICA_BLOCK) memset(l, 0, sizeof l), memset(r, 0, sizeof r), memset(fall, 0, sizeof fall), memset(&o, 0, sizeof o);
    if (p->own_env) {
        u32 v = (u32)(p - g_voice), got = 0;
        if (g_env_run) got = g_env_run(v, l, r, n);
        else while (got < n && g_env(v, &l[got], &r[got])) got++;
        ends = got < n; /* the envelope's release has ended */
        n = got;
        if (n) p->gain_l = l[n - 1u], p->gain_r = r[n - 1u];
    } else {
        for (u32 i = 0; i < AICA_BLOCK; i++) l[i] = p->gain_l, r[i] = p->gain_r;
        heard = p->gain_l != 0.0f || p->gain_r != 0.0f; /* off: it adds zeroes, which change no accumulator */
        if (fading) {
            ends = p->release <= n;
            if (ends) n = p->release - 1u;
            for (u32 i = 0; i < n; i++) fall[i] = p->env, p->env *= RELEASE_STEP;
            p->release -= n;
            if (ends) p->env *= RELEASE_STEP, p->release = 0;
        }
    }
    source(p, &o, n);
    if (heard) add_block(acc, &o, fading ? fall : NULL, p->stem, l, r, n);
    if (ends) p->playing = 0;
}

/* Adds one voice into the accumulators, advancing it by n output frames. */
static void voice_mix(Voice *p, float *acc, u32 n)
{
    u32 i = p->delay < n ? p->delay : n;
    p->delay -= i;
    for (; i < n && p->playing; i += AICA_BLOCK) aica_mix_block(p, acc + 2u * i, n - i < AICA_BLOCK ? n - i : AICA_BLOCK);
}
