/* CE DirectSound uses the Dreamcast audio device and its sound RAM.
 * Never hand a host DirectSound pointer to a translated function. */
#ifndef DC_CE_SOUND_H
#define DC_CE_SOUND_H
#include "aica.h"

static u32 sound_object, sound_refs, sound_level;
enum { SOUND_SLOTS = 21 };
#include "sound_stream.h"
static u32 primary_sound, primary_refs;
static int primary_playing;
typedef struct {
    u32 size;
    f32 position[3], velocity[3], front[3], top[3];
    f32 distance, rolloff, doppler;
} CeListener;
static CeListener listener, pending;

static u32 primary_method(u32 index, const PortTcArgs *args)
{
    static const GUID buffer = {0x279afa85, 0x4981, 0x11ce, {0xa5, 0x21, 0, 0x20, 0xaf, 0x0b, 0xe5, 0x60}};
    static const GUID spatial = {0x279afa84, 0x4981, 0x11ce, {0xa5, 0x21, 0, 0x20, 0xaf, 0x0b, 0xe5, 0x60}};
    const u32 *r = args->r;
    u32 which = index / SOUND_SLOTS, method = index % SOUND_SLOTS;
    if (!primary_refs || r[0] != primary_sound + which * 4u) {
        port_exit("invalid primary sound buffer", PORT_EXIT_FAILED);
        return 0;
    }
    if (!method) {
        const GUID *iid = ce_span(r[1], sizeof *iid);
        u32 *out = ce_span(r[2], 4);
        *out = 0;
        if (!memcmp(iid, &spatial, sizeof *iid)) *out = primary_sound + 4u;
        else if (!memcmp(iid, &buffer, sizeof *iid) || !memcmp(iid, &ce_unknown, sizeof *iid)) *out = primary_sound;
        else return (u32)E_NOINTERFACE;
        primary_refs++;
        return 0;
    }
    if (method == 1) return ++primary_refs;
    if (method == 2) {
        if (!--primary_refs) sound_refs--;
        return primary_refs;
    }
    if (!which && method == 12 && !r[1] && !r[2] && !(r[3] & ~1u)) {
        /* The primary plays the device mix, not a separate sample. */
        audio_start();
        primary_playing = 1;
        return 0;
    }
    if (!which && method == 9) {
        *(u32 *)ce_span(r[1], 4) = (u32)primary_playing;
        return 0;
    }
    if (which && (method == 3 || method == 10)) { /* Get/SetAllParameters */
        CeListener *state = ce_span(r[1], sizeof *state);
        if (state->size != sizeof *state) return (u32)E_INVALIDARG;
        if (method == 3) *state = listener;
        else {
            if (r[2] > 1) return (u32)E_INVALIDARG;
            pending = *state;
            if (!r[2]) listener = pending;
        }
        return 0;
    }
    if (which && method >= 11 && method <= 16) {
        /* SH-4 passes the D3DVALUEs in FR4 onward. Each still consumes its
         * argument slot before the final DS3D_IMMEDIATE / DS3D_DEFERRED. */
        u32 n = method == 13 ? 6u : method == 14 || method == 16 ? 3u : 1u;
        u32 apply = n == 1 ? r[2] : args->s[n + 1u];
        if (apply > 1) return (u32)E_INVALIDARG;
        size_t offset;
        switch (method) {
        case 11: offset = offsetof(CeListener, distance); break;
        case 12: offset = offsetof(CeListener, doppler); break;
        case 13: offset = offsetof(CeListener, front); break;
        case 14: offset = offsetof(CeListener, position); break;
        case 15: offset = offsetof(CeListener, rolloff); break;
        default: offset = offsetof(CeListener, velocity); break;
        }
        if (n == 1 && !(args->fr[0] >= 0 && args->fr[0] <= 10)) return (u32)E_INVALIDARG;
        memcpy((u8 *)&pending + offset, args->fr, n * sizeof(f32));
        if (!apply) memcpy((u8 *)&listener + offset, args->fr, n * sizeof(f32));
        return 0;
    }
    if (which && method == 17) { /* CommitDeferredSettings */
        listener = pending;
        return 0;
    }
    port_log("Windows CE: unresolved primary sound interface %u method %u, args %08x %08x %08x\n",
             which, method, r[1], r[2], r[3]);
    port_exit("missing Windows CE primary sound operation", PORT_EXIT_FAILED);
    return 0;
}

static u32 sound_method(u32 method, const PortTcArgs *args)
{
    static const GUID iid = {0x279afa83, 0x4981, 0x11ce, {0xa5, 0x21, 0, 0x20, 0xaf, 0x0b, 0xe5, 0x60}};
    const u32 *r = args->r;
    if (!sound_refs || r[0] != sound_object) {
        port_exit("invalid DirectSound device", PORT_EXIT_FAILED);
        return 0;
    }
    switch (method) {
    case 0: return com_query(r, &iid, &sound_refs);
    case 1: return ++sound_refs;
    case 2: return --sound_refs;
    case 3: {
        const u32 *desc = ce_span(r[1], 20);
        if (desc[4]) {
            const u16 *fmt = ce_span(desc[4], 16);
            u32 rate = fmt[2] | (u32)fmt[3] << 16;
            if (desc[0] == 20 && (desc[1] == 0x180 || desc[1] == 0x10082) && !desc[3] &&
                fmt[1] == 1 && ((fmt[0] == 0x20 && fmt[7] == 4) || (fmt[0] == 1 && fmt[7] == 16)) &&
                r[2] && !r[3])
            {
                u32 status = create_audio_stream(desc[2], rate, desc[1], fmt[7], r[2]);
                if (status || (desc[1] & 0x100))
                    port_log("Windows CE: sound buffer %u bytes, %u Hz, %u bits, flags %x -> %08x\n",
                             desc[2], rate, fmt[7], desc[1], status);
                return status;
            }
        }
        if (desc[0] == 20 && desc[1] == 0x11 && !desc[2] && !desc[3] && !desc[4] &&
            r[2] && !r[3] && !primary_refs) { /* PRIMARYBUFFER | CTRL3D */
            if (!primary_sound) primary_sound = com_create(2, SOUND_SLOTS, primary_method);
            if (!primary_sound) return (u32)E_OUTOFMEMORY;
            const CeListener initial = {sizeof initial, {0}, {0}, {0, 0, 1}, {0, 1, 0}, 1, 1, 1};
            listener = pending = initial;
            primary_refs = 1;
            primary_playing = 0;
            sound_refs++;
            *(u32 *)ce_span(r[2], 4) = primary_sound;
            return 0;
        }
        break;
    }
    case 6: /* SetCooperativeLevel */
        if (r[1] != CE_WINDOW || !created || !r[2] || r[2] > 4) return (u32)E_INVALIDARG;
        sound_level = r[2];
        return 0;
    case 7: /* Compact: requires priority access to the primary. */
        return sound_level < 2 ? 0x88780046u : 0; /* DSERR_PRIOLEVELNEEDED */
    }
    port_log("Windows CE: unresolved IDirectSound method %u, args %08x %08x %08x\n",
             method, r[1], r[2], r[3]);
    port_exit("missing DirectSound operation", PORT_EXIT_FAILED);
    return 0;
}

static u32 create_sound(const CeImport *imp, const PortTcArgs *args)
{
    const u32 *r = args->r;
    if (sound_refs || r[0] || !r[1] || r[2]) return unsupported(imp, args);
    if (!sound_object) sound_object = com_create(1, 11, sound_method);
    if (!sound_object || !aica_ram()) return (u32)E_OUTOFMEMORY;
    sound_refs = 1;
    sound_level = 1;
    *(u32 *)ce_span(r[1], 4) = sound_object;
    port_log("Windows CE: DirectSoundCreate on AICA\n");
    return 0;
}
#endif
