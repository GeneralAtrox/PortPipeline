/* DirectSound 8 cut at its API (role dsound), answered by name like xbp_d3d.c: the objects a title creates are real
 * blocks in guest memory, so it can hold and call them. A sound buffer keeps its bytes (Lock hands out one or two
 * windows on them, across the end; SetBufferData points them at the title's own) and is a voice of xbp_dsound_mix.c:
 * Play, Stop, the play cursor, the loop region, frequency and volume act on it, and the mixer plays it through the
 * base's sound output on the machine's clock, so a movie player that times its pictures by the cursor moves on. A
 * stream gets the vtables its constructor writes (gen/tables.c xbp_dsound_stream_vt) and finishes each packet it is
 * given as the cursor reaches its end, signalling the packet event. A name not here keeps M0's answer (0) and is logged.
 * Methods are found by the class and the method, so the C API (IDirectSoundBuffer_Play) and the C++ one
 * (DirectSound::CDirectSoundBuffer::Play, `this` 0x1C below the interface) are one answer.
 *
 * Nearest existing: xbp_hle.c's M0 answers (one zeroed block for DirectSoundCreate); port/saturn/sat_audio.c (a
 * console's voices on the base's output). */
#include <math.h>
#include <string.h>
#include "xbp_dsound.h"
#include "xbp_rewind_internal.h"
#include "base.h"

#define A(i) rd32(c->esp + 4u + 4u * (i))
#define OBJ_BYTES 0x100u
/* Packets remain guest-owned until the device signals completion. Keep
 * only their fields because the packet descriptor itself can be on the stack. */
#define STREAM_SLOTS 16u
/* The 4721 movie player requests 256 slots and prefills more than 64
 * packets while paused. Keep the per-stream descriptor limit below. */
#define MAX_PACKETS 256u
typedef struct XdsPacket { u32 data, size, completed, status, event, discontinuity; } XdsPacket;
typedef struct XdsQueue {
    u32 owner, limit, head, count, paused;
    XdsPacket packet[MAX_PACKETS];
} XdsQueue;
static XdsQueue queues[STREAM_SLOTS];
static u32 rejected;
static u32 block(u32 bytes);
#include "xbp_dsound_spatial.h"
static u32 s_buffers, s_streams, s_packets, s_unknown, s_calls;

static u32 block(u32 bytes)
{
    u32 p = xbp_alloc(bytes, 32u, 0, XBP_KRES, 1);
    if (p == 0xFFFFFFFFu) xbp_stop("memory", "no room for a DirectSound object", bytes);
    for (u32 k = 0; k < bytes; k += 4u) wr32(XBP_KSEG | (p + k), 0);
    return XBP_KSEG | p;
}

/* CreateSoundBuffer's DSBUFFERDESC {dwSize, dwFlags, dwBufferBytes, lpwfxFormat, lpMixBins, dwInputMixBin} */
static void new_buffer(u32 desc, u32 pp)
{
    u32 o = block(OBJ_BYTES), n = desc ? rd32(desc + 8u) : 0, data = 0;
    wr32(o + 0x80u, XDS_MAGIC);
    if (n && n <= 0x01000000u) data = block((n + 31u) & ~31u);
    else n = 0;
    wr32(o + 0x88u, data); /* the bytes the kit made, freed with the object at the last Release */
    XdsVoice *v = xds_voice_new(o, desc ? rd32(desc + 12u) : 0, data, n);
    if (v && desc) {
        voice_flags(v, rd32(desc + 4u));
        if (rd32(desc + 16u)) mix_bins(v, rd32(desc + 16u));
    }
    if (pp) wr32(pp, o);
    s_buffers++;
}

static void new_stream(u32 desc, u32 pp, u32 *ret)
{
    u32 slot = 0;
    while (slot < STREAM_SLOTS && queues[slot].owner) slot++;
    if (slot == STREAM_SLOTS) { *ret = 0x8007000eu; return; }
    u32 o = block(OBJ_BYTES);
    XdsVoice *v = xds_voice_new(o, desc ? rd32(desc + 8) : 0, 0, 0);
    if (!v) { xbp_free(o); *ret = 0x8007000eu; return; }
    wr32(o + 0x80u, XDS_MAGIC);
    queues[slot].owner = o;
    u32 limit = desc ? rd32(desc + 4) : 0;
    queues[slot].limit = limit && limit < MAX_PACKETS ? limit : MAX_PACKETS;
    v->stream = slot + 1;
    if (desc) voice_flags(v, rd32(desc));
    if (desc && rd32(desc + 20)) mix_bins(v, rd32(desc + 20));
    for (u32 k = 0; xbp_dsound_stream_vt[k] != 0xFFFFFFFFu; k += 2u)
        wr32(o + xbp_dsound_stream_vt[k], xbp_dsound_stream_vt[k + 1u]);
    if (pp) wr32(pp, o);
    s_streams++;
}

static void put(u32 at, u32 v)
{
    if (at) wr32(at, v);
}

/* Lock(this, offset, bytes, ppv1, pdw1, ppv2, pdw2, flags): a window to the end, and the rest from the start */
static void lock(XbCpu *c, XdsVoice *v)
{
    u32 size = v ? v->size : 0, off = A(1), n = A(2), first;
    if (A(7) & 1u && v) off = xds_write_cursor(v); /* DSBLOCK_FROMWRITECURSOR */
    if (A(7) & 2u) off = 0, n = size;              /* DSBLOCK_ENTIREBUFFER */
    if (!size) off = n = 0;
    else off %= size;
    if (n > size) n = size;
    /* Ring-buffer writers lock successive windows rather than uploading
     * a whole static sample. Remember partial fills even before Play. */
    if (v && n && n < size) v->partial = 1;
    first = n < size - off ? n : size - off;
    put(A(3), first ? v->data + off : 0), put(A(4), first);
    put(A(5), n > first ? v->data : 0), put(A(6), n - first);
}

/* The method of a class's function: "IDirectSoundBuffer_Play" or "DirectSound::CDirectSoundBuffer::Play" -> "Play" */
static const char *method(const char *name, const char *cls)
{
    const char *p = strstr(name, cls);
    size_t n = strlen(cls);
    if (!p || (p[n] != '_' && p[n] != ':')) return NULL;
    for (p += n; *p == '_' || *p == ':'; p++) {}
    return p;
}

static int buffer_call(const char *m, XbCpu *c, u32 *ret)
{
    XdsVoice *v = xds_voice(A(0));
    if (!strcmp(m, "Lock")) lock(c, v);
    else if (!v) return 0;
    else if (!strcmp(m, "SetBufferData")) v->data = A(1), v->size = A(2), v->pos = 0, v->blk_at = v->partial = 0;
    else if (!strcmp(m, "Play") || !strcmp(m, "PlayEx")) xds_play(v, (A(3) & 1u) != 0); /* (r1, r2 | timestamp, flags) */
    else if (!strcmp(m, "Stop") || !strcmp(m, "StopEx")) v->playing = 0;
    else if (!strcmp(m, "GetStatus")) put(A(1), v->playing ? 1u | (v->looping ? 4u : 0) : 0); /* PLAYING, LOOPING */
    else if (!strcmp(m, "GetCurrentPosition")) xds_pump(), put(A(1), xds_cursor(v)), put(A(2), xds_write_cursor(v));
    else if (!strcmp(m, "SetCurrentPosition")) xds_set_cursor(v, A(1));
    else if (!strcmp(m, "SetLoopRegion")) v->loop_start = A(1), v->loop_len = A(2);
    else if (!strcmp(m, "SetFrequency")) v->freq = A(1);
    else if (!strcmp(m, "SetPitch")) {
        /* Xbox pitch is absolute, in 4096ths of an octave from the APU clock. */
        s32 pitch = (s32)A(1);
        if (pitch < -8192 || pitch > 8191) *ret = 0x80070057u;
        else v->freq = (u32)(48000.0f * exp2f((f32)pitch / 4096.0f) + 0.5f);
    }
    else if (!strcmp(m, "SetHeadroom")) v->headroom = powf(10.0f, -(f32)A(1) / 2000.0f);
    else if (!strcmp(m, "SetMixBins") || !strcmp(m, "SetMixBinVolumes")) mix_bins(v, A(1));
    else if (source_call(v, m, c, ret)) return 1;
    else if (!strcmp(m, "SetVolume")) v->gain = volume(A(1));
    else if (!strcmp(m, "SetFormat")) xds_format(v, A(1));
    else if (!strcmp(m, "AddRef")) *ret = ++v->ref;
    else if (!strcmp(m, "Release")) {
        *ret = v->ref ? --v->ref : 0;
        if (!*ret) {
            u32 o = v->obj, data = rd32(o + 0x88u);
            xds_voice_free(v);
            if (data) xbp_free(data);
            xbp_free(o);
        }
    } else return 0;
    return 1;
}

static void attach(XdsVoice *v, XdsQueue *q)
{
    const XdsPacket *p = &q->packet[q->head];
    v->data = q->count ? p->data : 0;
    v->size = q->count ? p->size : 0;
    v->blk_at = 0;
    if (!q->count) v->playing = 0, v->pos = 0;
}

void xds_complete(XdsVoice *v, int flush)
{
    XdsQueue *q = queues + v->stream - 1;
    while (q->count) {
        XdsPacket p = q->packet[q->head];
        q->head = (q->head + 1) % MAX_PACKETS;
        q->count--;
        if (p.discontinuity) v->pos = 0;
        attach(v, q);
        put(p.completed, flush ? 0u : p.size);
        put(p.status, flush ? 0x80004004u : 0u);
        if (p.event) xbp_event_signal(p.event);
        s_packets++;
        if (!flush) break;
    }
}

/* Process(this, input, output): queue an XMEDIAPACKET and return immediately. */
static void process(XbCpu *c, XdsVoice *v, u32 *ret)
{
    u32 p = A(1);
    XdsQueue *q = queues + v->stream - 1;
    if (!p) return;
    XdsPacket entry = {rd32(p), rd32(p+4), rd32(p+8), rd32(p+12), rd32(p+16), 0};
    if (q->count >= q->limit || (entry.size && !xbp_ram(entry.data, entry.size))) {
        if (++rejected == 1)
            port_log("dsound: packet refused (queue %u/%u, paused %u, bytes %u, data %08x)\n",
                     q->count, q->limit, q->paused, entry.size, entry.data);
        *ret = 0x80004005u;
        return;
    }
    if (xbp_trace_files() && v->tag == 1 && v->bits == 16) {
        u32 peak = 0;
        for (u32 i = 0; i + 1 < entry.size; i += 2) {
            s32 sample = (s16)rd16(entry.data + i);
            u32 level = (u32)(sample < 0 ? -sample : sample);
            if (level > peak) peak = level;
        }
        port_log("dsound: PCM stream %x %u Hz %u ch %u bytes peak %u gain %g at %u\n",
                 v->obj, v->rate, v->ch, entry.size, peak, v->gain, xbp_frame_number());
    }
    put(entry.completed, 0);
    /* The XMO producer reuses a buffer as soon as its status differs
     * from E_PENDING. NT's STATUS_PENDING is a different value. */
    put(entry.status, 0x8000000au);
    q->packet[(q->head + q->count) % MAX_PACKETS] = entry;
    if (!q->count++) {
        attach(v, q);
        if (!q->paused) xds_play(v, 0);
    }
}

void rw_streams(RwState *s) { RW(queues); }

static int stream_call(const char *m, XbCpu *c, u32 *ret)
{
    u32 o = A(0);
    XdsVoice *v = xds_voice(o);
    if (!v && o >= 4) v = xds_voice(o - 4);
    if (!v || !v->stream) return 0;
    XdsQueue *q = queues + v->stream - 1;
    if (!strcmp(m, "Process")) process(c, v, ret);
    else if (!strcmp(m, "SetHeadroom")) v->headroom = powf(10.0f, -(f32)A(1) / 2000.0f);
    else if (source_call(v, m, c, ret)) return 1;
    else if (!strcmp(m, "SetFormat")) xds_format(v, A(1));
    else if (!strcmp(m, "SetMixBins") || !strcmp(m, "SetMixBinVolumes")) mix_bins(v, A(1));
    else if (!strcmp(m, "Pause")) {
        /* Pause freezes both the PCM cursor and packet completion. A title
         * can also prefill a paused stream before starting a movie. */
        q->paused = A(1) != 0;
        if (q->paused) v->playing = 0;
        else if (q->count) xds_play(v, 0);
    }
    else if (!strcmp(m, "Discontinuity")) {
        /* Drain the last packet in order. Do not carry a fractional
         * resampling position into the next independent stream segment. */
        if (q->count) q->packet[(q->head + q->count - 1) % MAX_PACKETS].discontinuity = 1;
        else v->pos = 0;
    }
    else if (!strcmp(m, "SetVolume")) v->gain = volume(A(1));
    else if (!strcmp(m, "GetStatus")) put(A(1), (q->count < q->limit ? 1u : 0u) |
                                         (q->paused ? 0x20000u : v->playing ? 0x10000u : 0u));
    else if (!strcmp(m, "FlushEx") || !strcmp(m, "Flush")) xds_complete(v, 1);
    else if (!strcmp(m, "AddRef")) *ret = ++v->ref;
    else if (!strcmp(m, "Release")) {
        *ret = --v->ref;
        if (!*ret) {
            o = v->obj;
            xds_complete(v, 1);
            memset(q, 0, sizeof *q);
            xds_voice_free(v);
            xbp_free(o);
        }
    } else return 0;
    return 1;
}

static int is(const char *name, const char *tail)
{
    size_t n = strlen(name), t = strlen(tail);
    return n >= t && !strcmp(name + n - t, tail);
}

/* The DSOUND section also contains compiler-generated static initializers
 * and the SDK's synchronized 3D algorithm selector. These write guest
 * globals only. Match the instructions independently of load addresses.
 * HLE runs on the one guest thread until this call has returned. */
static int sdk_globals(const XbpFn *f)
{
    u32 a = f->addr;
    if (f->purge || !xbp_ram(a, 11)) return 0;
    if (rd16(a) == 0x05c7 && rd8(a + 10) == 0xc3) {
        wr32(rd32(a + 2), rd32(a + 6));
        return 1;
    }
    if (!xbp_ram(a, 40) || rd16(a) != 0xe856 || rd16(a + 6) != 0x3d83 ||
        rd32(a + 12) != 0xf0b60f02 || rd16(a + 16) != 0x0576 || rd8(a + 18) != 0xe8 ||
        rd32(a + 23) != 0x745ef685 || rd8(a + 39) != 0xc3) return 0;
    u32 mode = rd32(a + 8), target = a + 23u + rd32(a + 19);
    if (!xbp_ram(target, 31) || rd32(target + 2) != mode) return 0;
    u32 value, p;
    if (rd16(target) == 0x2583 && !rd8(target + 6)) {
        value = 0;
        p = target + 7;
    } else if (rd16(target) == 0x05c7) {
        value = rd32(target + 6);
        p = target + 10;
    } else return 0;
    if (rd16(p) != 0x05c7 || rd16(p + 10) != 0x05c7 || rd8(p + 20) != 0xc3) return 0;
    if (rd32(mode) > 2) {
        wr32(mode, value);
        wr32(rd32(p + 2), rd32(p + 6));
        wr32(rd32(p + 12), rd32(p + 16));
    }
    return 1;
}

int xbp_dsound_role(const XbpFn *f, XbCpu *c, u32 *ret)
{
    const char *n = f->name, *m;
    *ret = 0;
    if (!n) return 0;
    if (!strcmp(n, "DirectSoundCreate")) {
        device_refs++;
        return 0; /* xbp_hle.c owns the singleton object */
    }
    s_calls++;
    if (!strncmp(n, "DSOUND@", 7) && sdk_globals(f)) return 1;
    if ((m = method(n, "DirectSoundStream")) != NULL && stream_call(m, c, ret)) return 1;
    if ((m = method(n, "DirectSoundBuffer")) != NULL && buffer_call(m, c, ret)) return 1;
    if ((m = method(n, "DirectSound")) != NULL && listener_call(m, c, ret)) return 1;
    if (is(n, "CreateSoundBuffer")) new_buffer(A(1), A(2)); /* IDirectSound_ and CDirectSound:: (this, desc, pp) */
    else if (is(n, "CreateSoundStream")) new_stream(A(1), A(2), ret);
    else if (!strcmp(n, "DirectSoundCreateBuffer")) new_buffer(A(0), A(1));
    else if (!strcmp(n, "DirectSoundCreateStream")) new_stream(A(0), A(1), ret);
    else if (!strcmp(n, "XFileCreateMediaObjectAsync")) {
        put(A(2), 0);
        *ret = 0x80004001u; /* E_NOTIMPL: no file media object was created */
    }
    else if (!strcmp(n, "WmaCreateDecoder") || !strcmp(n, "WmaCreateDecoderEx")) {
        /* sound_helper runs the translated factory. An old SDK cut
         * without a body cannot construct a usable XMO. */
        port_log("dsound: missing translated %s at %08x\n", n, f->addr);
        put(A(7), 0);
        *ret = 0x80004005u;
    }
    else if (!strcmp(n, "IDirectSound_GetTime")) {
        if (!A(1)) *ret = 0x80070057u;
        else {
            /* Movies time their frames from this device clock. Keep the clock
             * offset after release, without changing system dates or file times. */
            u32 out = A(1);
            u64 t = xbp_system_time();
            if (!xbp_deterministic_clock) {
                /* Offline fast-forward accumulates a host-specific offset
                 * that survives the restart into a fixed-clock room. */
                t += port_speed_offset_100ns();
                xbp_state_event(&t, sizeof t);
            }
            wr32(out, (u32)t);
            wr32(out + 4u, (u32)(t >> 32));
        }
    }
    else if (is(n, "GetStatus")) put(A(1), 0);
    else if (is(n, "DoWork")) xds_pump();
    else if (is(n, "GetCurrentPosition")) put(A(1), 0), put(A(2), 0);
    else if (is(n, "GetInfo")) {
        for (u32 k = 0; k < 16u; k += 4u) wr32(A(1) + k, 0);
    } else {
        if (s_unknown++ < 32u) port_log("dsound: %s answered 0 (not modelled)\n", n);
        return 0;
    }
    return 1;
}

void xbp_dsound_report(void)
{
    port_log("dsound: %u buffers, %u streams, %u packets finished; %u named calls, %u not modelled\n", s_buffers, s_streams,
             s_packets, s_calls, s_unknown);
    port_log("dsound: %u stream packets rejected\n", rejected);
    xds_mix_report();
}
