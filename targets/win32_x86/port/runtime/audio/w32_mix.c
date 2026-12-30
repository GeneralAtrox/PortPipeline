#include "w32_history.h"
/* DirectSound source clocks advance only here. The base owns the device. */
#include "w32_packs.h"
#include "audio_out.h"
#include <intrin.h>
extern u64 w_buffer_slots[W_OBJECTS/64];

static AudioOut *output;
static u32 device_rate,hz=22050, channels=2, bits=16, fraction;
static int started,attempted;
static u64 submitted;

u32 w_audio_lead(u32 rate) { return (rate*60+999)/1000; }

void w_audio_pause(void)
{
    if (output) { audio_out_pause(output); audio_out_clear(output); }
    started=0;
}

/* A gap is the device asking for sound the guest had not queued. */
static void shut(void)
{
    if (!output) return;
    w_audio_pause();
    u32 us=0,gaps=audio_out_gaps(output,&us);
    port_log("audio verdict: %s rate=%u submitted=%llu gaps=%u gap_ms=%.3f\n",
        gaps || !submitted ? "fail" : "pass",device_rate,submitted,gaps,us/1000.0);
    audio_out_close(output);
    output=NULL; submitted=0;
}

void w_mix_format(u32 rate,u32 ch,u32 depth)
{
    if (rate!=hz) {
        if (output && !w_replaying) shut();
        if (!w_replaying) attempted=0;
        for (u32 i=0;i<w_object_count;++i) {
            WObject *o=w_objects+i;
            if (o->type==W_BUFFER) o->audio.fraction=(u32)((u64)o->audio.fraction*rate/hz);
        }
    }
    hz=rate; channels=ch; bits=depth;
}

/* What the real device missed. A headless or replayed run opens none. */
void w_audio_report(void)
{
    u32 missing=0,gaps=output ? audio_out_gaps(output,&missing) : 0;
    fprintf(stderr,"audio device=%s rate=%u underruns=%u missing_us=%u\n",
            !output ? "none" : audio_out_dummy(output) ? "dummy" : "physical",device_rate,gaps,missing);
}

void w_audio_close(void)
{
    w_music_close();
    w_audio_pause();
    shut();
}

static s32 sample(WObject *b,u32 ch)
{
    u32 addr=b->data+b->audio.cursor+(ch%b->audio.channels)*(b->audio.bits/8);
    s32 v=b->audio.bits==8 ? ((s32)rd8(addr)-128)*256 : (s16)rd16(addr);
    v=(s32)((s64)v*b->audio.gain/65536);
    if (ch ? b->audio.pan<0 : b->audio.pan>0) v=(s32)((s64)v*b->audio.attenuation/65536);
    return v;
}

static s16 limit(s32 v)
{
    if (v>32767) v=32767;
    if (v< -32768) v=-32768;
    if (bits==8) v&=~255;
    return (s16)v;
}

void w_audio(u32 ms)
{
    while (ms--) {
        s32 mix[192][2]={0};
        s16 pcm[192][2];
        fraction+=hz;
        u32 n=fraction/1000;
        fraction%=1000;
        int active=w_wave_mix(mix,n);
        active|=w_music_mix(mix,n,hz);
        /* Preserve slot order while skipping pages of unrelated objects. */
        u64 mask=0;
        for (u32 base=0;mask || base<w_object_count;) {
            if (!mask) {
                mask=w_buffer_slots[base/64];
                base+=64;
                continue;
            }
            unsigned long bit;
            _BitScanForward64(&bit,mask);
            mask&=mask-1;
            u32 i=base-64+bit;
            if (i>=w_object_count) break;
            WObject *b=w_objects+i;
            if (!b->refs || b->type!=W_BUFFER || !b->audio.playing || !b->bytes) continue;
            if ((b->flags&1) && !b->audio.write_primary) continue;
            active=1;
            float gain[2]={1,1};
            u32 rate=b->flags&16 ? w_spatial_gain(b,gain) : b->audio.rate;
            for (u32 j=0;j<n && b->audio.playing;++j) {
                mix[j][0]+=(s32)((float)sample(b,0)*gain[0]);
                mix[j][1]+=(s32)((float)sample(b,1)*gain[1]);
                b->audio.fraction+=rate;
                b->audio.cursor+=w_stride(b)*(b->audio.fraction/hz);
                b->audio.fraction%=hz;
                if (b->audio.cursor>=b->bytes) {
                    if (!b->audio.loop) b->audio.playing=b->audio.cursor=b->audio.fraction=0;
                    else b->audio.cursor%=b->bytes;
                }
            }
        }
        if (!active && !w_samples) continue;
        u32 left=w_wave_gain(0),right=w_wave_gain(1);
        for (u32 j=0;j<n;++j) {
            s32 l=mix[j][0],r=mix[j][1];
            if (channels==1) l=r=(l+r)/2;
            pcm[j][0]=limit((s32)((s64)l*left/65536));
            pcm[j][1]=limit((s32)((s64)r*right/65536));
            if (pcm[j][0] || pcm[j][1]) ++w_nonzero_samples;
        }
        w_pcm_hash=w_hash(w_pcm_hash,pcm,n*4);
        w_samples+=n;
        if (w_headless || w_replaying || w_playback || !w_focused) continue;
        if (output && hz!=device_rate) {
            shut(); attempted=0;
        }
        if (!attempted) {
            /* Opening the device can block for hundreds of milliseconds.
             * Exclude that host pause before queuing the first guest sample. */
            u64 begin=w_host_begin();
            attempted=1; device_rate=hz;
            output=audio_out_open(hz);
            w_host_end(begin);
        }
        if (output) {
            audio_out_put(output,pcm,n*4);
            submitted+=n;
            /* Keep 60 ms in reserve across host scheduling and file I/O. */
            if (!started || !(w_ms%16)) {
                u32 queued=audio_out_queued(output)/4,lead=w_audio_lead(hz);
                if (!started && queued>=lead) {
                    audio_out_start(output); started=1;
                } else if (started) audio_out_steer(output,queued,lead);
                static u32 known;
                u32 missing=0,gaps=audio_out_gaps(output,&missing);
                if (gaps>known) port_log("audio: gap %u at %u ms, frame %u, %u us missed so far\n",gaps,w_ms,w_frames,missing);
                known=gaps;
            }
        }
    }
}

void w_state_mix(Snapshot *s)
{
    w_state_acm(s); w_state_mmio(s); w_state_mci(s);
    w_state_mixer(s);
    w_state_wave(s);
    SAVE(w_pcm_hash);
    SAVE(w_samples);
    SAVE(w_nonzero_samples);
    SAVE(hz);
    SAVE(channels);
    SAVE(bits);
    SAVE(fraction);
}
