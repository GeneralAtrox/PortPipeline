#include "n64_audio.h"
#include "audio_stems.h"
#include "netplay.h"

static int voices[16],wet;
void stems_init(void) {
    audio_stems_begin();
    wet=audio_stem_register("reverb","Reverb",AUDIO_ADVANCED);
    for (int i=0;i<16;i++) {
        char id[24],label[32];
        snprintf(id,sizeof(id),"rsp%d",i+1);
        snprintf(label,sizeof(label),"RSP voice group %d",i+1);
        voices[i]=audio_stem_register(id,label,AUDIO_ADVANCED);
    }
}
float voice_gain(u32 state) {
    return np_current()?1.0f:audio_stem_gain(voices[(state>>4)&15]);
}
float reverb_gain(void) { return np_current()?1.0f:audio_stem_gain(wet); }
