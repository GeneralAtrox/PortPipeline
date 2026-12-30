#include "n64_audio.h"
#include "n64_gbi.h"
#include "audio_out.h"
#include "audio_stems.h"

static FILE *wav;
static AudioOut *device;
static u32 rate,length,reserve_ms;
static int headless,started;
u32 audio_wav_from;
static s16 pcm[0x20000];
static u64 wav_at; /* the guest clock the WAV is written up to */

/* --wav-from: the WAV starts at that VI's clock, not at the first buffer after it. */
static void wav_origin(void) {
    u64 back=(u64)(m.vi-audio_wav_from+1)*vi_period();
    if (audio_wav_from && m.next_vi>back && wav_at<m.next_vi-back) wav_at=m.next_vi-back;
}
/* The DAC is silent while the FIFO is empty. That time goes in the WAV too, or it runs short of the guest clock. */
static void wav_silence(u64 to) {
    static const u8 zero[4096]={0};
    if (to<=wav_at) return;
    u64 n=((to-wav_at)*rate+23437500)/46875000*4;
    while (n) {
        u32 part=n<sizeof(zero)?(u32)n:(u32)sizeof(zero);
        length+=(u32)fwrite(zero,1,part,wav);
        n-=part;
    }
    wav_at=to;
}

void audio_open(const char *path,int silent,u32 buffer_ms) {
    reserve_ms=buffer_ms;
    headless=silent;
    if (path) {
        wav=fopen(path,"wb");
        if (wav) fseek(wav,44,SEEK_SET);
    }
}
void audio_clear(void) {
    wav_at=m.clock; /* a loaded state or a rewind: the clock jumped, not the DAC */
    if (device) audio_out_clear(device);
}
void audio_close(void) {
    if (wav) {
        if (rate && m.vi>=audio_wav_from) { wav_origin(); wav_silence(m.clock); }
        u32 hdr[]={0x46464952,length+36,0x45564157,0x20746d66,16,0x20001,rate,rate*4,0x100004,0x61746164,length};
        rewind(wav);
        fwrite(hdr,1,sizeof(hdr),wav);
        fclose(wav);
        wav=NULL;
    }
    if (device) audio_out_close(device);
    device=NULL;
    started=0;
}
void ai_write(u32 n) {
    if (!n || m.ai_next) return;
    u64 duration=n*46875000ull*(m.ai[4]+1)/48681812/4;
    u64 start=m.ai_due?m.ai_due:m.clock; /* when the DAC reaches this buffer */
    if (!m.ai_due) m.ai_due=m.clock+duration;
    else m.ai_next=m.ai_due+duration;
    u8 *src=span(m.ai[0]&0xfffff8,n);
    if (quiet_step) { wav_at=start+duration; return; } /* re-run frames were already heard */
    if (!src || (headless && !wav)) return;
    if (!rate) {
        rate=48681812/(1+(m.ai[4]&16383));
        if (!headless) {
            device=audio_out_open(rate);
            if (device && !reserve_ms) audio_out_start(device);
        }
    }
    float gain=audio_stem_gain(AUDIO_MASTER);
    for (u32 i=0;i<n/2;i++) pcm[i]=clamp16((s64)((float)(s16)be16(src+2*i)*gain));
    if (wav && m.vi>=audio_wav_from) {
        wav_origin();
        wav_silence(start);
        length+=(u32)fwrite(pcm,1,n,wav);
        wav_at=start+duration;
    }
    if (device && audio_out_queued(device)<rate) {
        audio_out_put(device,pcm,n);
        if (!reserve_ms) return;
        u32 queued=audio_out_queued(device),target=rate*4*reserve_ms/1000;
        if (started) audio_out_steer(device,queued/4,target/4); /* feedback is in stereo frames */
        else if (queued>=target) {
            audio_out_start(device);
            started=1;
        }
    }
}
u32 audio_gaps(void) {
    u32 missing;
    return device?audio_out_gaps(device,&missing):0;
}
