/* The WASAPI endpoint and the XAudio2 engine play through one stream. Either
   pack can be built alone, so what they share is this guest record. */
#pragma once
#include "w64.h"
#define RING64 8192
typedef struct Endpoint {
    u64 wave_frames;
    u32 events,prefill;
    u64 obj[8],buffer,ring,event,wave,callback,user;
    u32 pending,started,initialized,callback_type;
    u32 floating,padding,last_ms,fraction;
    u32 frames,head,mixed; /* The buffer asked for, its next write, the last mixer block. */
} Endpoint;
/* Adds what the guest queued on the endpoint to a block of stereo PCM.
   Returns how many frames it had. */
static inline u32 w_blend(Machine *m,s16 *pcm,u32 frames)
{
    if(!m->d.endpoint) return 0;
    Endpoint *e=(Endpoint *)M(m->d.endpoint,sizeof(Endpoint));
    if(!e->started) return 0;
    u32 n=e->padding<frames?e->padding:frames,at=e->head+RING64-e->padding;
    e->mixed=m->d.ms;
    if(n){
        const s16 *ring=(const s16 *)R(e->ring,4*RING64);
        for(u32 i=0;i<2*n;i++){
            s32 v=pcm[i]+ring[(2*at+i)%(2*RING64)];
            pcm[i]=(s16)(v>32767?32767:v< -32768?-32768:v);
        }
        e->padding-=n;
    }
    if(e->event) PUT(e->event,4,1);
    return n;
}
