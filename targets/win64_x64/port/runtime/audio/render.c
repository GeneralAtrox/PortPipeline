/* Guest COM vtables contain dispatch tokens. Only copied stereo PCM leaves the VM. */
#include "mixing.h"
#include <windows.h>
#include <objbase.h>
#define TOKEN (PROC64+0x20000)
#define FRAMES 960
#define NOFACE 0x80004002u
#define POINTER 0x80004003u
#define BADARG 0x80070057u
enum { ENUMERATOR=1, DEVICE, CLIENT, RENDER, COLLECTION, STORE, FLOW };
static u64 object(Machine *m,Endpoint *e,u32 kind)
{
    if(!e->obj[kind]){
        u64 p=w_alloc(m,16+16*8);
        if(!p) return 0;
        PUT(p,8,p+16);
        for(u32 i=0;i<16;i++) PUT(p+16+8ull*i,8,TOKEN+8ull*(16*kind+i));
        e->obj[kind]=p;
    }
    u64 a=e->obj[kind];
    PUT(a+8,4,GET(a+8,4)+1);
    return a;
}
static u64 give(Machine *m,Endpoint *e,u32 kind,u64 out)
{
    if(!out) return BADARG;
    u64 v=object(m,e,kind);
    PUT(out,8,v);return v?0:0x8007000e;
}
static int pcm(Machine *m,u64 fmt)
{
    return fmt && GET(fmt,2)==1 && GET(fmt+2,2)==2 && GET(fmt+14,2)==16 &&
           GET(fmt+12,2)==4 && GET(fmt+4,4)>=8000 && GET(fmt+4,4)<=192000;
}
static int format(Machine *m,u64 fmt)
{
    if(!w_try_ptr(m,fmt,16,0) || GET(fmt+2,2)!=2) return 0;
    u64 tag=GET(fmt,2),rate=GET(fmt+4,4),align=GET(fmt+12,2),bits=GET(fmt+14,2);
    if(rate<8000 || rate>192000 || GET(fmt+8,4)!=rate*align) return 0;
    if(tag==0xfffe){
        /* KSDATAFORMAT_SUBTYPE_PCM and IEEE_FLOAT differ only in Data1. */
        static const u8 tail[]={0,0,0x10,0,0x80,0,0,0xaa,0,0x38,0x9b,0x71};
        if(!w_try_ptr(m,fmt,40,0) || GET(fmt+16,2)<22 || GET(fmt+18,2)!=bits ||
           (GET(fmt+20,4) && GET(fmt+20,4)!=3) || memcmp(R(fmt+28,12),tail,12)) return 0;
        tag=GET(fmt+24,4);
    }
    if(tag==1 && bits==16 && align==4) return 1;
    if(tag==3 && bits==32 && align==8) return 2;
    return 0;
}
/* Play what is queued against the time that has passed. */
static void drain(Endpoint *e)
{
    u32 n=e->fraction/1000<e->padding?e->fraction/1000:e->padding;
    e->padding-=n;e->fraction-=1000*n;
}
/* Guest time moves a display frame at once, which can exceed what one packet
   covers. A device would have signalled an event client again meanwhile, so
   the uncovered time waits for its next packet. Beyond two buffers, or for a
   client that polls, it was silence. */
static void advance(Machine *m,Endpoint *e)
{
    u32 elapsed=m->d.ms-e->last_ms;
    e->last_ms=m->d.ms;
    if(!e->started || !elapsed) return;
    /* A mixer takes its own share with each frame. In a long load without frames the clock
       plays on, or the guest would find the device stuck and give it up. */
    if(m->mix_frame && m->d.ms-e->mixed<100) return;
    u64 ticks=(u64)elapsed*m->d.rate+e->fraction;
    u64 most=1000ull*(e->padding+(e->event?2*e->frames:0));
    e->fraction=(u32)(ticks<most?ticks:most+ticks%1000);
    drain(e);
    if(e->event && e->padding<e->frames) PUT(e->event,4,1);
}
static s16 sample(float x)
{
    if(x!=x) return 0;
    if(x>=1.0f) return 32767;
    if(x<=-1.0f) return -32768;
    return (s16)(x*32768.0f);
}
static void signal_event(Machine *m,Endpoint *e)
{
    if(e->event && e->started && e->padding<e->frames) PUT(e->event,4,1);
}
/* Flush only newly submitted samples. Stop/Start must not replay old padding. */
static void submit(Machine *m,Endpoint *e,u32 n)
{
    if(!n || !m->output || m->mix_frame) return;
    const s16 *ring=(const s16 *)R(e->ring,4*RING64);
    u32 pos=(e->head+RING64-n)%RING64;
    while(n){
        u32 block=min(n,min(RING64-pos,FRAMES));
        m->output(m,ring+2*pos,block);
        n-=block;pos=(pos+block)%RING64;
    }
}
/* Plays the frames at once, or leaves them in the ring for the mixer. */
static void queue(Machine *m,Endpoint *e,u32 n,int silent)
{
    const u8 *p=silent?NULL:(const u8 *)R(e->buffer,(u64)n*(e->floating?8:4));
    s16 *ring=(s16 *)M(e->ring,4*RING64);
    for(u32 i=0;i<2*n;i++){
        s16 v=0;
        if(p && e->floating){float x;memcpy(&x,p+4ull*i,4);v=sample(x);}
        else if(p) memcpy(&v,p+2ull*i,2);
        ring[(2*e->head+i)%(2*RING64)]=v;
    }
    e->head=(e->head+n)%RING64;e->padding+=n;
    if(!e->started) e->prefill+=n;
    else{
        submit(m,e,n);
        if(e->fraction>=1000){drain(e);signal_event(m,e);}
    }
}
static const u16 mix[]={1,2,48000,0,60928,2,4,16,0};
/* What Windows mixes in: 32-bit float, always in the extensible form. */
static const u16 shared[]={0xfffe,2,48000,0,56320,5,8,32,22,32,3,0,3,0,0,16,128,0xaa00,0x3800,0x719b};
/* IPropertyStore::GetValue for the friendly name, GUID and shared format. */
static u64 property(Machine *m,u32 slot,u64 key,u64 out)
{
    if(slot!=5 || !key || !out) return NOFACE;
    memset(M(out,24),0,24);
    u32 id=(u32)GET(key,4),pid=(u32)GET(key+16,4);
    const wchar_t *text=id==0xa45c254e && pid==14?L"W64 Speakers":
        id==0x1da5d803 && pid==4?L"{5dd05c67-1d5e-4a43-9f1e-6bb4f3a0a664}":NULL;
    if(text){PUT(out,2,31);PUT(out+8,8,w_copy(m,text,2*(wcslen(text)+1)));}
    else if(id==0xf19f064d && !pid){PUT(out,2,65);PUT(out+8,4,18);PUT(out+16,8,w_copy(m,mix,18));}
    return 0;
}
static u64 method(Machine *m,Endpoint *e,u32 id)
{
    u32 kind=id/16,slot=id%16;
    u64 a=A(0),b=A(1),c=A(2);
    if(!kind || kind>FLOW || !a || e->obj[kind]!=a) return BADARG;
    if(slot==0){
        static const u32 iid[]={0,0xa95664d2,0xd666063f,0x1cb9ad4c,0xf294acfc,0x0bd7a1be,0x886d8eeb,0x1be09788};
        if(!b || !c) return BADARG;
        PUT(c,8,0);
        if(kind==DEVICE && GET(b,4)==iid[FLOW]) return give(m,e,FLOW,c);
        if(GET(b,4) && GET(b,4)!=iid[kind]) return NOFACE;
        return give(m,e,kind,c);
    }
    if(slot==1 || slot==2){
        u32 refs=(u32)GET(a+8,4);
        if(slot==1) ++refs;else if(refs) --refs;
        PUT(a+8,4,refs);
        if(!refs && (kind==CLIENT || kind==RENDER) &&
           (!e->obj[CLIENT] || !GET(e->obj[CLIENT]+8,4)) &&
           (!e->obj[RENDER] || !GET(e->obj[RENDER]+8,4))){
            e->event=0;e->started=e->initialized=e->pending=e->padding=e->fraction=e->events=e->prefill=0;
        }
        return refs;
    }
    if(kind==ENUMERATOR){
        if(slot==3 && (b==0 || b==2)) return give(m,e,COLLECTION,A(3));
        if(slot==4 && !b) return give(m,e,DEVICE,A(3));
        if(slot==5 && !wcscmp(w_wide(m,b),L"W64")) return give(m,e,DEVICE,c);
        if(slot<=5) return 0x80070490;
        return 0; /* The single endpoint never changes, so a callback never fires. */
    }
    if(kind==COLLECTION){
        if(slot==3){PUT(b,4,1);return 0;}
        if(slot==4 && !b) return give(m,e,DEVICE,c);
    }
    if(kind==DEVICE){
        if(slot==3){
            if(!b || !A(4)) return POINTER;
            PUT(A(4),8,0);
            if(GET(b,4)==0x1cb9ad4c) return give(m,e,CLIENT,A(4));
            return NOFACE; /* Let IAudioClient3 probes retry the base interface. */
        }
        if(slot==4 && !b) return give(m,e,STORE,c);
        if(slot==5){PUT(b,8,w_copy(m,L"W64",8));return 0;}
        if(slot==6){PUT(b,4,1);return 0;}
    }
    if(kind==STORE) return property(m,slot,b,c);
    if(kind==FLOW && slot==3 && b){PUT(b,4,0);return 0;} /* eRender */
    if(kind==CLIENT){
        if(slot==3){
            if(e->initialized) return 0x88890002;
            if(!A(5)) return POINTER;
            if(b>1 || (s64)A(3)<0 || (s64)A(4)<0) return BADARG;
            int type=format(m,A(5));
            if(b || !type) return 0x88890008;
            if(!e->ring) e->ring=w_alloc(m,4*RING64);
            if(!e->ring) return 0x8007000e;
            u64 want=(min(A(3),100000000ull)*GET(A(5)+4,4)+9999999)/10000000;
            e->frames=want<FRAMES?FRAMES:want>RING64?RING64:(u32)want;
            e->events=!!(c&0x40000); /* AUDCLNT_STREAMFLAGS_EVENTCALLBACK */
            e->floating=type==2;e->last_ms=m->d.ms;
            m->d.rate=(u32)GET(A(5)+4,4);e->initialized=1;return 0;
        }
        if(slot==7 || slot==8){
            u64 out=slot==8?b:A(3);
            if(slot==7 && b>1) return BADARG;
            if(slot==7 && (!c || (!b && !out))) return POINTER;
            if(out) PUT(out,8,0);
            if(slot==7 && b) return 0x88890008; /* No exclusive endpoint. */
            if(slot==7 && format(m,c)) return 0;
            if(!out) return POINTER;
            u64 copy=w_copy(m,shared,sizeof shared);
            if(!copy) return 0x8007000e;
            PUT(out,8,copy);return slot==8?0:1;
        }
        if(slot==9){
            if(!b && !c) return POINTER;
            if(b) PUT(b,8,100000);
            if(c) PUT(c,8,30000);
            return 0;
        }
        if(!e->initialized) return 0x88890001;
        if(slot<=6 && !b) return POINTER;
        if(slot==4){PUT(b,4,e->frames);return 0;}
        if(slot==5){PUT(b,8,(10000000ull*e->frames+m->d.rate-1)/m->d.rate);return 0;}
        if(slot==6){PUT(b,4,e->padding);return 0;}
        if(slot==10){
            if(e->started) return 0x88890005;
            if(e->events && !e->event) return 0x88890014;
            e->started=1;
            submit(m,e,e->prefill);
            e->prefill=0;signal_event(m,e);return 0;
        }
        if(slot==11){if(!e->started) return 1;e->started=0;return 0;}
        if(slot==12){
            if(e->started) return 0x88890005;
            if(e->pending) return 0x8889000b;
            e->padding=e->fraction=e->prefill=0;return 0;
        }
        if(slot==13){
            if(!e->events) return 0x88890011;
            if(b<HEAP64 || !w_try_ptr(m,b,8,1) || GET(b+4,4)>1) return BADARG;
            e->event=b;signal_event(m,e);return 0;
        }
        if(slot==14){
            if(!b || !c) return POINTER;
            PUT(c,8,0);
            if(GET(b,4)==0xf294acfc) return give(m,e,RENDER,c);
        }
    }
    if(kind==RENDER){
        if(slot==3){
            if(!c) return POINTER;
            if(!b) return 0;
            if(e->pending) return 0x88890007;
            if(b>e->frames-e->padding) return 0x88890006;
            if(!e->buffer) e->buffer=w_alloc(m,8*RING64);
            if(!e->buffer) return 0x8007000e;
            e->pending=(u32)b;PUT(c,8,e->buffer);return 0;
        }
        if(slot==4){
            if(b && !e->pending) return 0x88890007;
            if(b && b!=e->pending) return 0x88890009;
            if(b) queue(m,e,(u32)b,(c&2)!=0);
            e->pending=0;return 0;
        }
    }
    return NOFACE;
}
static u64 wave(Machine *m,Endpoint *e,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("waveOutGetErrorTextW")){
        if(!b || !U(2)) return 11;
        const wchar_t *text=a==0?L"No error":a==2?L"Invalid device ID":
            a==32?L"Unsupported wave format":a==33?L"Wave device still playing":
            a==34?L"Unprepared wave buffer":a==35?L"Synchronous device":L"Audio device error";
        PUT(b,2,0);
        if(a>35 || (a>21 && a<32)) return 2;
        size_t n=wcslen(text);
        if(n>=U(2)) n=U(2)-1;
        memcpy(M(b,2*n+2),text,2*n);PUT(b+2*n,2,0);return 0;
    }
    if(IS("waveOutGetNumDevs")) return 1;
    if(IS("waveInGetNumDevs")) return 0;
    if(IS("waveInGetDevCapsA") || IS("waveInGetDevCapsW")) return 2;
    if(IS("waveOutGetDevCapsA") || IS("waveOutGetDevCapsW")){
        if(a && U(0)!=UINT32_MAX && a!=e->wave) return 2;
        u32 off=IS("waveOutGetDevCapsA")?40:72;
        if(!b || U(2)<off+12) return 11;
        memset(M(b,off+12),0,off+12);
        if(off==40) memcpy(M(b+8,4),"W64",4);
        else memcpy(M(b+8,8),L"W64",8);
        PUT(b+off,4,0xfff);PUT(b+off+4,2,2);
        return 0;
    }
    if(IS("waveOutOpen")){
        if(!pcm(m,c)) return 32;
        if(U(5)&1) return 0;
        if(!a || e->wave) return 4;
        e->wave=w_alloc(m,8);if(!e->wave) return 7;
        e->wave_frames=0;m->d.rate=(u32)GET(c+4,4);PUT(e->wave,4,m->d.rate);
        e->callback=A(3);e->user=A(4);e->callback_type=U(5)&0x70000;
        PUT(a,8,e->wave);return 0;
    }
    if(!a || a!=e->wave) return 5;
    if(IS("waveOutClose")){w_free(m,e->wave);e->wave=0;return 0;}
    if(IS("waveOutReset")){e->wave_frames=0;return 0;}
    if(IS("waveOutGetPosition")){
        if(!b || U(2)<12) return 11;
        u32 type=(u32)GET(b,4);
        if(type!=2 && type!=4) type=1;
        PUT(b,4,type);
        PUT(b+4,4,type==2?e->wave_frames:type==4?e->wave_frames*4:e->wave_frames*1000/GET(a,4));
        return 0;
    }
    if(c<48 || !b) return 11;
    u32 flags=(u32)GET(b+24,4);
    if(IS("waveOutPrepareHeader")){PUT(b+24,4,flags|2);return 0;}
    if(IS("waveOutUnprepareHeader")){PUT(b+24,4,flags&~2u);return 0;}
    if(IS("waveOutWrite")){
        if(!(flags&2)) return 34;
        u32 n=(u32)GET(b+8,4);
        if((n&3) || (n && !GET(b,8))) return 11;
        e->wave_frames+=n/4;
        if(m->output && n>=4) m->output(m,(s16 *)R(GET(b,8),n),n/4);
        PUT(b+24,4,(flags|1)&~16u);
        if(e->callback_type==0x50000 && e->callback) PUT(e->callback,4,1);
        if(e->callback_type==0x30000 && e->callback) w_call(m,e->callback,a,0x3bd,e->user,b);
        return 0;
    }
    return 2;
}
u64 w_audio(Machine *m,const char *name)
{
    if(!m->d.endpoint) m->d.endpoint=w_alloc(m,sizeof(Endpoint));
    if(!m->d.endpoint) return 0x8007000e;
    Endpoint *e=(Endpoint *)M(m->d.endpoint,sizeof(Endpoint));
    advance(m,e);
    if(IS("@clock")) return 0;
    u64 a=A(0),b=A(1);
    if(IS("lookup")){
        const char *sym=STR(b);
        if(!strcmp(sym,"AvSetMmThreadCharacteristicsW") || !strcmp(sym,"AvSetMmThreadCharacteristicsA")) return TOKEN;
        if(!strcmp(sym,"AvRevertMmThreadCharacteristics")) return TOKEN+8;
        return 0;
    }
    if(IS("@dispatch")){
        u32 id=(u32)((m->cpu.rip-TOKEN)/8);
        if(id<16) return 0; /* AVRT unavailable. */
        return method(m,e,id);
    }
#ifdef W64_WINRT
    if(IS("CoInitialize")) return w_winrt(m,name);
#endif
    if(IS("CoCreateInstance")){
        static const GUID cls={0xbcde0395,0xe52f,0x467c,{0x8e,0x3d,0xc4,0x57,0x92,0x91,0x69,0x2e}};
        if(memcmp(R(a,16),&cls,16)) return 0x80040154;
        if(GET(A(3),4)!=0xa95664d2) return NOFACE;
        return give(m,e,ENUMERATOR,A(4));
    }
    if(IS("CLSIDFromString")) return (u32)CLSIDFromString(w_wide(m,a),(GUID *)M(b,16));
    if(IS("StringFromCLSID")){
        wchar_t text[40];
        int n=StringFromGUID2((GUID *)R(a,16),text,40);
        if(!n) return BADARG;
        PUT(b,8,w_copy(m,text,2ull*n));return 0;
    }
    if(IS("PropVariantClear")){
        u32 type=(u32)GET(a,2);
        if(type==30 || type==31 || type==72) w_free(m,GET(a+8,8));
        if(type==65 || type==0x1011) w_free(m,GET(a+16,8));
        memset(M(a,24),0,24);return 0;}
    if(!strncmp(name,"wave",4)) return wave(m,e,name);
    return 0;
}
