/* MusyX's DSP microcode at the level of its command lists (game.json "musyx": "run": the translated engine builds them in
 * salBuildCommandList and mails them, gc_dsp.c). One list is one 5 ms frame of 160 samples at 32 kHz, in words:
 *    0 SPB       a studio begins: its buses (main, aux A, aux B; left, right, surround) empty, its depop ramps added
 *    1 BUF v a b another studio's main from the last frame mixed in at three volumes
 *    2 PB        its voices, a chain of parameter blocks (next at words 0..1), mixed into the buses
 *    3           the voices end
 *    4/5 OUT IN  aux A / B: the bus written out for the game's effect, the processed buffer of two frames ago added to main
 *    16 OUT IN   the same for a Pro Logic II studio's aux B
 *    6 BUF       the studio's main written out (left, right, surround: 160 32-bit samples each, 0x280 bytes apart)
 *    17 SUR      the final mix empties
 *    9 BUF       a master studio's main added to the final mix
 *    14 SUR DST  the final mix out: surround folded into left and right, 16-bit stereo to DST (right first, as AI plays)
 *    13 NEXT n   the list goes on at NEXT (n bytes); 15 ends it
 * A voice's parameter block (94 words, the engine's _PB) gives its sample in ARAM (DSP ADPCM, PCM16 or PCM8, its loop and
 * end, as the DSP's accelerator reads them), the pitch (16.16 samples a sample), the envelope (a volume and a delta a
 * sample), nine bus volumes with deltas, and up to five updates a sub-frame of 32 samples (word, value pairs). Its
 * position, decoder history and volumes are written back, and the depop words take its last sample on each bus.
 * Resampling is a 4-point Catmull-Rom over the block's history in place of the microcode's polyphase tables; ITD, HRTF
 * and the FIR are not done.
 *
 * Nearest existing: gc_snd.c's gc_mix (the cut API's mixer, voices of host PCM); the engine side is the game's own,
 * as External/pso-decomp/src/musyx/runtime/hw_dspctrl.c decompiles it. */
#include "gc_rewind_internal.h"
#include <string.h>
#include "gc.h"
#include "gc_dsp_simd.h"
#include "gc_hook.h"
#include "base.h"
#include "audio_stems.h"
#if __has_include("gc_native_c.h")
#include "gc_native_c.h"
#endif
#ifdef GC_B2_PCM
int gc_b2_pcm_sample(u32 cur, u32 end, GcPcmOverride *out);
#endif

#define N 160u
#define SUB 32u
enum { P_NEXT = 0, P_SRCSEL = 4, P_CTRL = 6, P_STATE = 7, P_LOOPTYPE = 8, P_MIX = 9, P_UPD = 34, P_UPDDATA = 39, P_DPOP = 41,
       P_VE = 50, P_LOOPFLAG = 55, P_FORMAT = 56, P_LOOPADDR = 57, P_ENDADDR = 59, P_CURADDR = 61, P_COEF = 63, P_PS = 80,
       P_YN1 = 81, P_YN2 = 82, P_RATIO = 83, P_FRAC = 85, P_HIST = 86, P_LOOPPS = 90, P_STREAMCNT = 93, P_WORDS = 94 };

typedef struct Bus { s32 v[3][N]; } Bus; /* left, right, surround */
static Bus s_main, s_aux[2], s_final;
static int s_stems;
static u32 s_frames, s_voices, s_voice_max, s_bad, s_unknown, s_live, s_peak_voice, s_peak_out;

static u8 *mem(u32 a, u32 n) { return a ? gc_ram(a, n) : NULL; }
static u16 g16(const u8 *p) { return (u16)(p[0] << 8 | p[1]); }
static u32 g32(const u8 *p) { return (u32)g16(p) << 16 | g16(p + 2); }
static void p32(u8 *p, u32 v) { p[0] = (u8)(v >> 24), p[1] = (u8)(v >> 16), p[2] = (u8)(v >> 8), p[3] = (u8)v; }
static s32 clamp(s32 v, s32 lo, s32 hi) { return v < lo ? lo : v > hi ? hi : v; }
static u32 w32(const u16 *pb, u32 at) { return (u32)pb[at] << 16 | pb[at + 1]; }

/* A bus in guest memory (three blocks of 160 big-endian 32-bit samples) out of or into a host bus */
static void bus_put(u32 addr, const Bus *b)
{
    u8 *p = mem(addr, 3u * N * 4u);
    if (!p) { s_bad++; return; }
    for (u32 c = 0; c < 3; c++)
        for (u32 i = 0; i < N; i++) p32(p + 4u * (c * N + i), (u32)b->v[c][i]);
}

static void bus_add(u32 addr, Bus *b, s32 vol, s32 cmask)
{
    const u8 *p = mem(addr, 3u * N * 4u);
    if (!p) { s_bad++; return; }
    for (u32 c = 0; c < 3; c++)
        for (u32 i = 0; cmask >> c & 1 && i < N; i++) b->v[c][i] += (s32)((s64)(s32)g32(p + 4u * (c * N + i)) * vol >> 15);
}

/* ---- one voice ---- */
typedef struct Acc { u32 cur, end, loop; GcPcmOverride sample; } Acc;

static u8 aram(u32 byte) { return gc_aram[byte & (GC_ARAM_SIZE - 1u)]; }

/* The accelerator's next sample at cur (nibbles for ADPCM, words for PCM16, bytes for PCM8), then on, or to the loop */
static s32 fetch(u16 *pb, Acc *a)
{
    u32 fmt = pb[P_FORMAT];
    s32 s;
    if (fmt == 0x0Au) s = (s16)(aram(a->cur * 2u) << 8 | aram(a->cur * 2u + 1u));
    else if (fmt == 0x19u) s = (s32)(s8)aram(a->cur) << 8;
    else {
        s32 nib, c1, c2, ps;
        if ((a->cur & 15u) == 0) pb[P_PS] = aram(a->cur >> 1), a->cur += 2u;
        ps = pb[P_PS];
        nib = aram(a->cur >> 1);
        nib = (a->cur & 1u) ? nib & 15 : nib >> 4;
        if (nib >= 8) nib -= 16;
        c1 = (s16)pb[P_COEF + 2u * (ps >> 4 & 7)], c2 = (s16)pb[P_COEF + 2u * (ps >> 4 & 7) + 1u];
        s = clamp((s32)(((s64)(nib << (ps & 15)) * 2048 + 1024 + (s64)c1 * (s16)pb[P_YN1] + (s64)c2 * (s16)pb[P_YN2]) >> 11), -32768, 32767);
        pb[P_YN2] = pb[P_YN1], pb[P_YN1] = (u16)s;
        /* Keep ADPCM history valid across live toggles. Two header nibbles per
         * 14 samples must never count as PCM, including on loop re-entry. */
        if (a->sample.pcm && a->cur >= a->sample.base) {
            u32 pos = a->cur - a->sample.base;
            u32 i = (pos >> 4) * 14u + (pos & 15u) - 2u;
            if ((pos & 15u) >= 2 && i < a->sample.count) s = a->sample.pcm[i];
        }
    }
    if (a->cur != a->end) return a->cur++, s;
    a->cur = a->loop;
    if (!pb[P_LOOPFLAG]) a->sample.pcm = NULL;
    if (fmt == 0) {
        if (!pb[P_LOOPFLAG]) pb[P_YN1] = pb[P_YN2] = 0; /* the engine's zero buffer follows a sample's end */
        else if (pb[P_LOOPTYPE] == 0) pb[P_PS] = pb[P_LOOPPS], pb[P_YN1] = pb[P_LOOPPS + 1], pb[P_YN2] = pb[P_LOOPPS + 2];
        else pb[P_PS] = pb[P_LOOPPS], pb[P_STREAMCNT]++; /* a stream goes round its buffer, the history kept */
    }
    return s;
}

/* Four independent Catmull-Rom evaluations. Each fixed-point shift
 * precedes the next addition, just as in the scalar Horner polynomial. */
static void catmull(s32 h[4][SUB], const s32 *phase, const s32 *env, s32 *samples)
{
    for (u32 i = 0; i < SUB; i += 4) {
        __m128i p0 = dsp_load(h[0] + i), p1 = dsp_load(h[1] + i), p2 = dsp_load(h[2] + i), p3 = dsp_load(h[3] + i);
        __m128i t = dsp_load(phase + i), d = _mm_sub_epi32(p1, p2);
        __m128i a = _mm_add_epi32(_mm_sub_epi32(p3, p0), _mm_add_epi32(d, _mm_slli_epi32(d, 1)));
        __m128i b = _mm_sub_epi32(_mm_sub_epi32(_mm_slli_epi32(p0, 1), _mm_add_epi32(p1, p3)), _mm_slli_epi32(d, 2));
        __m128i v = _mm_add_epi32(dsp_scale(a, t, 16), b);
        v = _mm_add_epi32(dsp_scale(v, t, 16), _mm_sub_epi32(p2, p0));
        v = _mm_add_epi32(p1, dsp_scale(v, t, 17));
        v = _mm_packs_epi32(v, v);
        v = _mm_srai_epi32(_mm_unpacklo_epi16(v, v), 16);
        dsp_store(samples + i, dsp_scale(v, dsp_load(env + i), 15));
    }
}

/* The buses a voice's mixer control sends to: main L, R, aux A L, R, aux B L, R, aux B S, main S, aux A S (the _PBMIX order) */
static void sends(u32 ctrl, int on[9])
{
    on[0] = on[1] = 1;
    on[2] = on[3] = (ctrl & 1u) != 0;
    on[4] = on[5] = (ctrl & 0x12u) != 0;
    on[6] = (ctrl & 2u) && (ctrl & 4u);
    on[7] = (ctrl & 4u) != 0;
    on[8] = (ctrl & 1u) && (ctrl & 0x14u);
}

static void voice(u32 addr)
{
    static const u8 bus_of[9][2] = {{0, 0}, {0, 1}, {1, 0}, {1, 1}, {2, 0}, {2, 1}, {2, 2}, {0, 2}, {1, 2}};
    static const u8 dpop_of[9] = {0, 3, 1, 4, 2, 5, 8, 6, 7}; /* aL aAuxAL aAuxBL aR aAuxAR aAuxBR aS aAuxAS aAuxBS */
    u8 *p = mem(addr, P_WORDS * 2u);
    const u8 *upd;
    u16 pb[P_WORDS];
    s16 hist[4];
    s32 last[9] = {0};
    int on[9];
    Acc a = {0};
    u32 frac, step, ui = 0;
    if (!p) { s_bad++; return; }
    for (u32 i = 0; i < P_WORDS; i++) pb[i] = g16(p + 2u * i);
    upd = mem(w32(pb, P_UPDDATA), 0x80);
    a.cur = w32(pb, P_CURADDR), a.end = w32(pb, P_ENDADDR), a.loop = w32(pb, P_LOOPADDR);
    for (u32 i = 0; i < 4; i++) hist[i] = (s16)pb[P_HIST + i];
    float gain = s_stems ? gc_stems_voice_gain(a.end, pb[P_LOOPTYPE], pb[P_LOOPFLAG], pb + P_COEF) : 1;
    frac = pb[P_FRAC];
    for (u32 k = 0; k < 5; k++) {
        for (u32 n = pb[P_UPD + k]; n && upd && ui + 4u <= 0x80u; n--, ui += 4u) {
            u32 w = g16(upd + ui);
            if (w < P_WORDS) pb[w] = g16(upd + ui + 2u);
            if (w == P_CURADDR || w == P_CURADDR + 1u) a.cur = w32(pb, P_CURADDR);
        }
        if (!pb[P_STATE]) continue;
#ifdef GC_B2_PCM
        if (!k || pb[P_UPD + k] || !a.sample.pcm) {
            a.sample.pcm = NULL;
            if (!pb[P_FORMAT] && !pb[P_LOOPTYPE]) gc_b2_pcm_sample(a.cur, a.end, &a.sample);
        }
#else
        if (gc_dsp_sample_hook && (!k || pb[P_UPD + k] || !a.sample.pcm)) {
            a.sample.pcm = NULL;
            if (!pb[P_FORMAT] && !pb[P_LOOPTYPE] &&
                !gc_dsp_sample_hook(a.cur, a.end, a.loop, pb + P_COEF, &a.sample)) a.sample.pcm = NULL;
        }
#endif
        s_live += k == 0;
        step = pb[P_SRCSEL] == 2u ? 0x10000u : w32(pb, P_RATIO);
        sends(pb[P_CTRL], on);
        s32 h[4][SUB], phase[SUB], env[SUB], samples[SUB];
        for (u32 i = 0; i < SUB; i++) {
            s32 ve = (s16)pb[P_VE];
            frac += step;
            for (u32 m = frac >> 16; m; m--) hist[0] = hist[1], hist[1] = hist[2], hist[2] = hist[3], hist[3] = (s16)fetch(pb, &a);
            frac &= 0xFFFFu;
            for (u32 j = 0; j < 4; j++) h[j][i] = hist[j];
            phase[i] = (s32)frac, env[i] = clamp(ve, 0, 0x7FFF);
            pb[P_VE] = (u16)clamp(ve + (s16)pb[P_VE + 1], 0, 0x7FFF);
        }
        catmull(h, phase, env, samples);
        for (u32 i = 0; i < SUB; i++) {
            s32 s = samples[i];
            if ((u32)(s < 0 ? -s : s) > s_peak_voice) s_peak_voice = (u32)(s < 0 ? -s : s);
            if (gain != 1) samples[i] = (s32)(s * gain);
        }
        for (u32 b = 0; b < 9; b++) {
            if (!on[b]) continue;
            u16 *v = &pb[P_MIX + 2u * b];
            Bus *bus = bus_of[b][0] ? &s_aux[bus_of[b][0] - 1u] : &s_main;
            last[b] = dsp_send(bus->v[bus_of[b][1]] + k * SUB, samples, v, pb[P_CTRL] & 8u ? v[1] : 0, 1, 0);
        }
    }
    pb[P_CURADDR] = (u16)(a.cur >> 16), pb[P_CURADDR + 1] = (u16)a.cur, pb[P_FRAC] = (u16)frac;
    for (u32 i = 0; i < 4; i++) pb[P_HIST + i] = (u16)hist[i];
    for (u32 b = 0; b < 9; b++) pb[P_DPOP + dpop_of[b]] = (u16)clamp(last[b], -32768, 32767);
    for (u32 i = 2; i < P_WORDS; i++) p[2u * i] = (u8)(pb[i] >> 8), p[2u * i + 1u] = (u8)pb[i]; /* next and curr stay the engine's */
    s_voices++;
}

/* ---- the list ---- */
static void studio_begin(u32 spb)
{
    const u8 *p = mem(spb, 54);
    static const u8 order[9][2] = {{0, 0}, {0, 1}, {0, 2}, {1, 0}, {1, 1}, {1, 2}, {2, 0}, {2, 1}, {2, 2}}; /* L R S, AL AR AS, BL BR BS */
    memset(&s_main, 0, sizeof s_main), memset(s_aux, 0, sizeof s_aux);
    if (!p) { s_bad++; return; }
    for (u32 b = 0; b < 9; b++) {
        Bus *bus = order[b][0] == 0 ? &s_main : &s_aux[order[b][0] - 1u];
        s32 v = (s32)g32(p + 6u * b), d = (s16)g16(p + 6u * b + 4u);
        for (u32 i = 0; i < N; i++, v += d) bus->v[order[b][1]][i] += v;
    }
}

static void final_out(u32 sur, u32 dst)
{
    u8 *o = mem(dst, N * 4u), *sp = mem(sur, N * 4u);
    if (!o) { s_bad++; return; }
    for (u32 i = 0; i < N; i++) {
        /* Fold surround into the wide master before applying the shared stereo knee.
         * Guest studio buses, sends and surround history retain their original levels. */
        s32 s = (s32)((s64)s_final.v[2][i] * 181 >> 8);
        s32 l = s_final.v[0][i] - s, r = s_final.v[1][i] + s;
        gc_dsp_limit(&l, &r);
        if ((u32)(l < 0 ? -l : l) > s_peak_out) s_peak_out = (u32)(l < 0 ? -l : l);
        if ((u32)(r < 0 ? -r : r) > s_peak_out) s_peak_out = (u32)(r < 0 ? -r : r);
        o[4 * i] = (u8)(r >> 8), o[4 * i + 1] = (u8)r, o[4 * i + 2] = (u8)(l >> 8), o[4 * i + 3] = (u8)l;
        if (sp) p32(sp + 4u * i, (u32)s_final.v[2][i]);
    }
}

void gc_musyx_dsp_frame(u32 list, u32 size)
{
    u32 at = 0, voices0 = s_voices, steps = 0;
    const u8 *c = mem(list, size);
    s_stems = gc_musyx_lo && audio_stems_active();
    s_frames++;
    while (c && steps++ < 4096u) {
        u32 op;
        if (at + 2u > size) break;
        op = g16(c + at);
#define W(i) g16(c + at + 2u * (i))
#define A(i) ((u32)W(i) << 16 | W((i) + 1))
        switch (op) {
        case 0: studio_begin(A(1)), at += 6; break;
        case 1: bus_add(A(1), &s_main, W(3), 7), bus_add(A(1), &s_aux[0], W(4), 7), bus_add(A(1), &s_aux[1], W(5), 7), at += 12; break;
        case 2: for (u32 pb = A(1), n = 0; pb && n < 256u; n++) {
                    const u8 *q = mem(pb, 4);
                    voice(pb);
                    pb = q ? g32(q) : 0;
                }
                at += 6; break;
        case 3: at += 2; break;
        case 4: case 5: case 16: {
            unsigned index = op == 4 ? 0 : 1;
            bus_put(A(1), &s_aux[index]);
            bus_add(A(3), &s_main, s_stems ? gc_stems_aux_gain(index) : 0x8000, 7);
            at += 10; break;
        }
        case 6: bus_put(A(1), &s_main), at += 6; break;
        case 17: memset(&s_final, 0, sizeof s_final), at += 6; break;
        case 9: bus_add(A(1), &s_final, 0x8000, 7), at += 6; break;
        case 14: final_out(A(1), A(3)), at += 10; break;
        case 13: size = W(3), c = mem(list = A(1), size), at = 0; break;
        case 15: c = NULL; break;
        default: s_unknown++, c = NULL; break;
        }
#undef W
#undef A
    }
    if (s_voices - voices0 > s_voice_max) s_voice_max = s_voices - voices0;
}

void gc_musyx_dsp_report(void)
{
    if (s_frames)
        port_log("musyx dsp: %u frames, %u voice blocks mixed (at most %u in a frame, %u playing), voice peak %u, out peak %u; %u bad "
                 "addresses, %u unknown commands\n", s_frames, s_voices, s_voice_max, s_live, s_peak_voice, s_peak_out, s_bad, s_unknown);
}

void gc_state_musyx_dsp(GcState *s)
{
    GC_FIELD(s_main); GC_FIELD(s_aux); GC_FIELD(s_final); GC_FIELD(s_stems);
}
