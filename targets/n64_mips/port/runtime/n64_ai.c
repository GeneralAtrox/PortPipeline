#include "n64_audio.h"
#include "n64_gbi.h"
#include "audio_out.h"
#include "audio_stems.h"

static FILE *wav;
static AudioOut *device;
static u32 rate,length,reserve_ms;
static int headless,started;
static s16 pcm[0x20000];

void audio_open(const char *path,int silent,u32 buffer_ms) {
    reserve_ms=buffer_ms;
    headless=silent;
    if (path) {
        wav=fopen(path,"wb");
        if (wav) fseek(wav,44,SEEK_SET);
    }
}
void audio_clear(void) { if (device) audio_out_clear(device); }
void audio_close(void) {
    if (wav) {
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
    if (!m.ai_due) m.ai_due=m.clock+duration;
    else m.ai_next=m.ai_due+duration;
    u8 *src=span(m.ai[0]&0xfffff8,n);
    if (!src || quiet_step || (headless && !wav)) return;
    if (!rate) {
        rate=48681812/(1+(m.ai[4]&16383));
        if (!headless) {
            device=audio_out_open(rate);
            if (device && !reserve_ms) audio_out_start(device);
        }
    }
    float gain=audio_stem_gain(AUDIO_MASTER);
    for (u32 i=0;i<n/2;i++) pcm[i]=clamp16((s64)((float)(s16)be16(src+2*i)*gain));
    if (wav) length+=(u32)fwrite(pcm,1,n,wav);
    if (device && audio_out_queued(device)<rate) {
        audio_out_put(device,pcm,n);
        if (!reserve_ms) return;
        u32 queued=audio_out_queued(device),target=rate*4*reserve_ms/1000;
        if (started) audio_out_steer(device,queued,target);
        else if (queued>=target) {
            audio_out_start(device);
            started=1;
        }
    }
}
