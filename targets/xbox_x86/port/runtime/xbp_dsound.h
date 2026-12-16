/* DirectSound's buffers as voices: xbp_dsound.c answers the API and keeps each buffer's voice here; xbp_dsound_mix.c
 * moves the voices on by the machine's clock and plays them through the base's sound output.
 *
 * Nearest existing: xbp_d3d.h (the D3D8 side's shared state between its files). */
#ifndef XBP_DSOUND_H
#define XBP_DSOUND_H
#include "xbp.h"
#include "base.h"

#define XDS_VOICES 512u
#define XDS_MAGIC 0x46554258u /* 'XBUF' at +0x80 of a buffer object, its voice's number + 1 at +0x84 */

typedef struct XdsVector { f32 x, y, z; } XdsVector;
typedef struct XdsCurve {
    u32 count;
    f32 points[32];
} XdsCurve;
typedef struct XdsSource {
    XdsVector pos, vel, axis;
    f32 minimum, maximum, outside;
    u32 inside_angle, outside_angle;
    u32 mode;                  /* DS3DMODE_NORMAL 0, HEADRELATIVE 1, DISABLE 2 */
    f32 direct, room, room_rolloff;
    XdsCurve curve;
} XdsSource;
typedef struct XdsVoice {
    u32 obj, data, size, ref;                 /* the title's object; its bytes (a guest address) and their size */
    u32 tag, ch, bits, rate, align, freq;     /* WAVEFORMATEX: tag 1 PCM or 0x69 Xbox ADPCM; freq: SetFrequency's, 0 none */
    u32 playing, looping, loop_start, loop_len; /* the loop region in bytes; length 0: the whole buffer */
    u32 blk_at;                               /* the ADPCM block decoded into blk, + 1; 0 none */
    u64 pos;                                  /* where it plays, in frames, 32.32 fixed point */
    u32 spatial, partial, mute_at_max;                     /* 3D control and partial Lock writes */
    f32 gain, headroom, speaker[6], send;
    XdsSource current, pending;
    u32 stream;
    s16 blk[128];
} XdsVoice;

XdsVoice *xds_voice(u32 obj); /* a buffer's voice, by its interface or its C++ object (interface - 0x1C); NULL if none */
XdsVoice *xds_voice_new(u32 obj, u32 wfx, u32 data, u32 size);
void xds_voice_free(XdsVoice *v);
void xds_format(XdsVoice *v, u32 wfx);
void xds_play(XdsVoice *v, int looping);
u32 xds_cursor(const XdsVoice *v);       /* the play cursor in bytes */
u32 xds_write_cursor(const XdsVoice *v); /* where the title may write: 10 ms past the play cursor */
void xds_set_cursor(XdsVoice *v, u32 bytes);
void xds_complete(XdsVoice *v, int flush);
void xds_commit(void);
void xds_room(s32 *pair, const s32 *send);
u32 xds_rate(const XdsVoice *v, f32 *left, f32 *right, f32 *send);
void xds_pump(void);                     /* the time since the last pump played: voices move on, the mix goes out */
void xds_stems_begin(void);
int xds_pcm_open(const char *path);
void xds_mix_report(void);

#endif
