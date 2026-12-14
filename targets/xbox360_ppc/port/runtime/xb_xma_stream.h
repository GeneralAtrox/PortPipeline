#include "xb_audio_stems.h"

/* Copy the next packet for this stream. Return an exhausted guest buffer even if its
 * last packet is still needed: the producer may wait for this before queuing more. */
static int append(Voice *v, u32 c, u32 *d0, u32 d1, int keep_buffer)
{
    if (!(*d0 & INPUT_VALID)) return 0;
    if (!(*d0 >> (20u + v->buf) & 1u)) v->buf ^= 1u;
    for (u32 k = 0; k < 2u; k++) {
        u32 valid = 1u << (20u + v->buf), count = (v->buf ? d1 : *d0) & 0xfffu;
        if (!(*d0 & valid)) return 0;
        u32 buf = v->buf, pkt = v->pkt;
        if (keep_buffer && pkt >= count) {
            /* A loop-end frame can borrow its tail from the next slot, but the
             * slot containing the loop must stay valid for the jump. */
            buf ^= 1u;
            pkt -= count;
            if (!(*d0 >> (20u + buf) & 1u) || pkt >= ((buf ? d1 : *d0) & 0xfffu)) return 0;
            count = pkt + 1u;
        }
        if (pkt < count) {
            u8 *p = v->win + v->n * PACKET_BYTES;
            u32 addr = rd32(c + (buf ? 24u : 20u)), g = guest_of(addr);
            if (!addr || (u64)g + (u64)(pkt + 1u) * PACKET_BYTES > 0x70000000ull ||
                !xb_mem_readable(g + pkt * PACKET_BYTES, PACKET_BYTES)) return 0;
            memcpy(p, tc_base + g + pkt * PACKET_BYTES, PACKET_BYTES);
            if (buf == v->buf) v->addr = addr;
            v->packet[v->n++] = v->pkt;
            u32 h = header(p), skip_mask = xma2(h) ? 0xffu : 0x7ffu, skip = h & skip_mask;
            v->pkt += skip == skip_mask ? 1u : skip + 1u;
            return 1;
        }
        *d0 &= ~valid;
        v->pkt -= count;
        v->held = v->n;
        v->addr = 0;
        v->pos = v->n ? v->pos : 32u;
        InterlockedIncrement64(&s_buffers);
        if (!(*d0 & INPUT_VALID)) break;
        v->buf ^= 1u;
    }
    return 0;
}

/* Updated by the context worker under s_lock. Count saturation here, before
 * the guest mixes the individual voices and the stereo output adds headroom. */
static u64 s_pcm_over, s_pcm_clipped;
static float s_pcm_peak;

#include "xb_peak.h"

/* Process only the audible interval, once per decoded frame. The guest may
 * drain it in several 128-word writes, including half a stereo subframe. */
static void protect_voice(Voice *v, u32 first, u32 last, u32 rate)
{
    static const unsigned rates[] = {24000, 32000, 44100, 48000};
    double gain = xb_audio.xma * (v->ch == 2 ? xb_audio.music : xb_audio.effects);
    double peak = 0;
    for (u32 c = 0; c < v->ch; ++c)
        for (u32 i = first; i < last; ++i) {
            float *p = &v->pcm[512u * c + i];
            if (!isfinite(*p)) *p = 0;
            double f = *p * gain;
            if (fabs(f) > peak) peak = fabs(f);
            s_pcm_over += f > 32767.0 || f < -32768.0;
        }
    if (peak > s_pcm_peak) s_pcm_peak = (float)peak;
    gain *= 0.94406088 / 32768.0;   /* nominal 0.5 dB synthesis headroom */
    PeakRamp ramp = peak_ramp(v->gain, peak * (0.94406088 / 32768.0), rates[rate]);
    for (u32 i = first; i < last; ++i) {
        double scale = gain * peak_next(&ramp);
        for (u32 c = 0; c < v->ch; ++c) {
            float *p = &v->pcm[512u * c + i];
            *p = (float)(peak_protect(*p * scale) * 32768.0);
        }
    }
    v->gain = ramp.gain;
}

static void output(Output *out, Voice *v, u32 count)
{
    for (u32 b = 0; b < count; b++) {
        u8 *dst = tc_base + out->addr + (out->wr + b) % out->blocks * BLOCK_BYTES;
        u32 first = (v->first + b) * 128u;
        for (u32 k = 0; k < 128u; k++) {
            u32 sample = first + k;
            float f = v->audible ? v->pcm[sample % v->ch * 512u + sample / v->ch] : 0.0f;
            s_pcm_clipped += f > 32767.0f || f < -32768.0f;
            s32 q = f >= 32767.0f ? 32767 : f <= -32768.0f ? -32768 : (s32)(f + (f < 0 ? -0.5f : 0.5f));
            dst[k * 2u] = (u8)((u32)q >> 8);
            dst[k * 2u + 1u] = (u8)q;
        }
    }
    out->wr = (out->wr + count) % out->blocks;
    out->room -= count;
    v->first += count;
}
