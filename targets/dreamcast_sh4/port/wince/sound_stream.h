/* DirectSound mono PCM and Yamaha ADPCM buffers. AICA counts samples while the
 * DirectSound lock, cursor and notification positions count bytes. */
#ifndef DC_CE_SOUND_STREAM_H
#define DC_CE_SOUND_STREAM_H

enum { RING_COUNT = 256 };
typedef struct {
    u32 refs, bytes, staging, start, last, loop, flags;
    u32 offset, first, second;
    u32 voice, address, rate, format, bits;
    s32 volume;
    u32 notices, notify[16][2];
} CeRing;
static CeRing rings[RING_COUNT];
static u32 ring_base, audio_staging;

/* Buffers occupy sound RAM independently of the 64 hardware voices.
 * A voice is needed only during playback. */
static u32 audio_space(u32 bytes)
{
    u32 start = 0;
    while (start <= AICA_RAM_SIZE - bytes) {
        u32 next = start;
        for (u32 i = 0; i < RING_COUNT; i++) {
            CeRing *s = &rings[i];
            if (s->refs && s->address < start + bytes && s->address + s->bytes > next)
                next = (s->address + s->bytes + 31u) & ~31u;
        }
        if (next == start) return start;
        start = next;
    }
    return UINT32_MAX;
}

static void sound_level_for(CeRing *s)
{
    /* Leave one 3 dB step of headroom for simultaneous music and effects. */
    u32 steps = 1u + (u32)(150 - s->volume) / 300;
    if (s->voice < AICA_VOICES) aica_voice_level(s->voice, steps >= 15 ? 0 : 15 - steps, 0);
}

static u32 play_buffer(CeRing *s)
{
    if (s->voice >= AICA_VOICES) {
        for (u32 i = 0; i < AICA_VOICES; i++) {
            if (aica_voice_playing(i)) continue;
            for (u32 j = 0; j < RING_COUNT; j++)
                if (rings[j].refs && rings[j].voice == i) rings[j].voice = AICA_VOICES;
            s->voice = i;
            break;
        }
        if (s->voice >= AICA_VOICES) return 0x8878000au;
    }
    /* The CE lock covers all 32 KiB of a full ADPCM ring. The AICA
     * loop end saturates at 0xffff samples in aica.c. */
    aica_voice_sample(s->voice, s->address, s->bytes * 8u / s->bits, s->format);
    aica_voice_rate(s->voice, s->rate);
    sound_level_for(s);
    aica_voice_play(s->voice, s->start * 8u / s->bits, (int)s->loop, 0, 0);
    return 0;
}

static void ring_tick(void *arg)
{
    (void)arg;
    for (u32 i = 0; i < RING_COUNT; i++) {
        CeRing *s = &rings[i];
        if (!s->refs || !s->notices || s->voice >= AICA_VOICES) continue;
        u32 now = aica_voice_position(s->voice, 0) * s->bits / 8u;
        for (u32 j = 0; j < s->notices; j++) {
            u32 at = s->notify[j][0];
            if (s->last <= now ? (s->last <= at && at < now) : (s->last <= at || at < now)) {
                CeEvent *e = &events[s->notify[j][1] - CE_EVENT_BASE];
                if (e->open) e->signalled = 1;
            }
        }
        s->last = now;
    }
}

static u32 ring_method(u32 index, const PortTcArgs *args)
{
    static const GUID buffer = {0x279afa85, 0x4981, 0x11ce, {0xa5, 0x21, 0, 0x20, 0xaf, 0x0b, 0xe5, 0x60}};
    static const GUID notify = {0xb0210783, 0x89cd, 0x11d0, {0xaf, 8, 0, 0xa0, 0xc9, 0x25, 0xcd, 0x16}};
    const u32 *r = args->r;
    u32 which = index / SOUND_SLOTS, method = index % SOUND_SLOTS;
    CeRing *s = &rings[which / 2u];
    u32 voice = s->voice;
    if (!s->refs || r[0] != ring_base + which * 4u) {
        port_exit("invalid DirectSound stream", PORT_EXIT_FAILED);
        return 0;
    }
    if (!method) {
        const GUID *iid = ce_span(r[1], sizeof *iid);
        u32 *out = ce_span(r[2], 4);
        *out = 0;
        if ((s->flags & 0x100) && !memcmp(iid, &notify, sizeof *iid)) *out = r[0] | 4u;
        else if (!memcmp(iid, &buffer, sizeof *iid) || !memcmp(iid, &ce_unknown, sizeof *iid)) *out = r[0] & ~4u;
        else return (u32)E_NOINTERFACE;
        s->refs++;
        return 0;
    }
    if (method == 1) return ++s->refs;
    if (method == 2) {
        if (!--s->refs) {
            if (voice < AICA_VOICES) aica_voice_stop(voice);
            sound_refs--;
        }
        return s->refs;
    }
    if ((which & 1u) && method == 3 && r[1] <= _countof(s->notify)) {
        const u32 *pairs = ce_span(r[2], r[1] * 8u);
        for (u32 i = 0; i < r[1]; i++) {
            u32 slot = pairs[2*i + 1] - CE_EVENT_BASE;
            if (slot >= _countof(events) || !events[slot].open || pairs[2*i] >= s->bytes)
                return (u32)E_INVALIDARG;
        }
        memcpy(s->notify, pairs, 8u * r[1]);
        s->notices = r[1];
        return 0;
    }
    if (!(which & 1u)) switch (method) {
    case 3: { /* GetCaps */
        u32 caps[5] = {sizeof caps, s->flags | 4u, s->bytes, 0, 0};
        u32 *out = ce_span(r[1], sizeof caps);
        if (*out != sizeof caps) return (u32)E_INVALIDARG;
        memcpy(out, caps, sizeof caps);
        return 0;
    }
    case 4: { /* GetCurrentPosition */
        if (!r[1] && !r[2]) return (u32)E_INVALIDARG;
        u32 cursor = s->start;
        int playing = voice < AICA_VOICES && aica_voice_playing(voice);
        if (playing) cursor = (aica_voice_position(voice, port_vblank_phase(0)) * s->bits / 8u) % s->bytes;
        /* Reserve the next mixer quantum while the voice is playing. */
        u32 lead = playing ? ((s->rate + 59u) / 60u * s->bits + 7u) / 8u : 0;
        if (r[1]) *(u32 *)ce_span(r[1], 4) = cursor;
        if (r[2]) *(u32 *)ce_span(r[2], 4) = (cursor + lead) % s->bytes;
        return 0;
    }
    case 6: *(s32 *)ce_span(r[1], 4) = s->volume; return 0;
    case 9:
        *(u32 *)ce_span(r[1], 4) = voice < AICA_VOICES && aica_voice_playing(voice) ? 1u | (s->loop << 2) : 0;
        return 0;
    case 11: { /* Lock */
        if (args->s[7] & ~2u) break;
        if (s->first || r[1] >= s->bytes || !r[3] || !args->s[4]) return (u32)E_INVALIDARG;
        u32 n = args->s[7] & 2u ? s->bytes : r[2];
        if (!n || n > s->bytes) return (u32)E_INVALIDARG;
        u32 first = n > s->bytes - r[1] ? s->bytes - r[1] : n;
        if (first < n && (!args->s[5] || !args->s[6])) return (u32)E_INVALIDARG;
        s->offset = r[1];
        s->first = first;
        s->second = n - first;
        *(u32 *)ce_span(r[3], 4) = s->staging + r[1];
        *(u32 *)ce_span(args->s[4], 4) = first;
        if (args->s[5]) *(u32 *)ce_span(args->s[5], 4) = s->second ? s->staging : 0;
        if (args->s[6]) *(u32 *)ce_span(args->s[6], 4) = s->second;
        return 0;
    }
    case 12: /* Play */
        if (r[1] || r[2] || (r[3] & ~1u)) break;
        s->loop = r[3];
        s->last = s->start;
        return play_buffer(s);
    case 13: /* SetCurrentPosition */
        if (r[1] >= s->bytes) return (u32)E_INVALIDARG;
        s->last = s->start = r[1];
        if (voice < AICA_VOICES && aica_voice_playing(voice)) return play_buffer(s);
        return 0;
    case 15: { /* DirectSound hundredths of dB to AICA 3 dB steps */
        if ((s32)r[1] > 0 || (s32)r[1] < -10000) return (u32)E_INVALIDARG;
        s->volume = (s32)r[1];
        sound_level_for(s);
        return 0;
    }
    case 18:
        if (voice >= AICA_VOICES) return 0;
        s->start = (aica_voice_position(voice, port_vblank_phase(0)) * s->bits / 8u) % s->bytes;
        aica_voice_stop(voice);
        s->voice = AICA_VOICES;
        return 0;
    case 19: { /* Unlock */
        if (!s->first || r[1] != s->staging + s->offset || r[2] != s->first ||
            (s->second && r[3] != s->staging) || args->s[4] != s->second) return (u32)E_INVALIDARG;
        u8 *dst = aica_ram() + s->address;
        memcpy(dst + s->offset, ce_span(r[1], s->first), s->first);
        if (s->second) memcpy(dst, ce_span(r[3], s->second), s->second);
        s->first = s->second = 0;
        return 0;
    }
    }
    port_log("Windows CE: unresolved sound stream %u method %u, args %08x %08x %08x\n",
             which, method, r[1], r[2], r[3]);
    port_exit("missing DirectSound stream operation", PORT_EXIT_FAILED);
    return 0;
}

static u32 create_audio_stream(u32 bytes, u32 rate, u32 flags, u32 bits, u32 result)
{
    if (!rate || !bytes || bytes > AICA_RAM_SIZE || bytes * 8u / bits > 65536u) return (u32)E_INVALIDARG;
    u32 address = audio_space(bytes);
    if (address == UINT32_MAX) return (u32)E_OUTOFMEMORY;
    if (!audio_staging) audio_staging = local_resize(0, AICA_RAM_SIZE, 0);
    if (!audio_staging) return (u32)E_OUTOFMEMORY;
    if (!ring_base) {
        ring_base = com_create(RING_COUNT * 2, SOUND_SLOTS, ring_method);
        if (!ring_base) return (u32)E_OUTOFMEMORY;
        port_add_vblank_task(ring_tick, NULL);
    }
    for (u32 i = 0; i < RING_COUNT; i++) {
        CeRing *s = &rings[i];
        if (s->refs) continue;
        u32 staging = audio_staging + address;
        memset(s, 0, sizeof *s);
        s->staging = staging;
        s->refs = 1;
        s->bytes = bytes;
        s->flags = flags;
        sound_refs++;
        memset(ce_span(staging, bytes), 0, bytes);
        memset(aica_ram() + address, 0, bytes);
        s->address = address;
        s->bits = bits;
        s->format = bits == 16 ? AICA_PCM16 : (flags & 2) ? AICA_ADPCM : AICA_ADPCM_STREAM;
        s->rate = rate;
        s->voice = AICA_VOICES;
        *(u32 *)ce_span(result, 4) = ring_base + 8u * i;
        return 0;
    }
    return (u32)E_OUTOFMEMORY;
}
#endif
