#include "w32_history.h"
#include "w32_packs.h"
#include "w32_loader.h"

enum { DONE=1, PREPARED=2, INQUEUE=16, BAD_FORMAT=32, PLAYING=33, UNPREPARED=34 };
typedef struct { u32 header,data,size,at; } Block;
typedef struct {
    u32 id,channels,bits,rate,head,count,paused,fn,instance,generation;
    Block queue[64];
} Wave;
static Wave wave;
static u32 serial;

void w_state_wave(Snapshot *s) { SAVE(wave); SAVE(serial); }

static void notify(u32 msg,u32 header)
{
    if (!wave.fn) return;
    w_guard(wave.fn,wave.generation);
    u32 args[]={wave.id,msg,wave.instance,header,0};
    w_callback(wave.fn,args,5,0);
}

static void complete(void)
{
    u32 flags=wave.queue[wave.head].header+16;
    wr32(flags,(rd32(flags)&~(u32)INQUEUE)|DONE);
    wave.head=(wave.head+1)%64;
    --wave.count;
    notify(0x3bd,flags-16);
}

static u32 open_wave(const u32 *a)
{
    u32 fmt=a[2];
    if (a[1]!=UINT32_MAX && a[1]) return 2;
    u32 mode=a[5]&0x70000;
    if (mode && (mode!=0x30000 || !w_instance(a[3]) || !w_code_page(a[3]))) return 8;
    if (!w_span(fmt,16,0) || rd16(fmt)!=1) return BAD_FORMAT;
    u32 channels=rd16(fmt+2),rate=rd32(fmt+4),bits=rd16(fmt+14);
    if (channels<1 || channels>2 || rate<1000 || rate>192000 || (bits!=8 && bits!=16) ||
        rd16(fmt+12)!=channels*bits/8 || rd32(fmt+8)!=rate*channels*bits/8) return BAD_FORMAT;
    if (a[5]&1) return 0;
    if (!w_span(a[0],4,1)) return 11;
    if (wave.id) return 4;
    wave.id=0x74000000+(++serial);
    wave.channels=channels; wave.bits=bits; wave.rate=rate;
    w_mix_format(rate,channels,bits);
    wr32(a[0],wave.id);
    if (mode) {
        wave.fn=a[3]; wave.instance=a[4]; wave.generation=w_instance(a[3]);
        notify(0x3bb,0);
    }
    return 0;
}

u32 w_wave(WApi api,const u32 *a)
{
    if (api==A_waveOutGetErrorTextA || api==A_waveOutGetErrorTextW ||
        api==A_waveInGetErrorTextA || api==A_waveInGetErrorTextW) {
        static const char *const errors[]={"No error","Unspecified error","Device ID out of range",
            "Driver failed to initialize","Device already allocated","Invalid device handle",
            "No driver","Out of memory","Function not supported","Invalid error number",
            "Invalid flag","Invalid parameter"};
        static const char *const wave_errors[]={"Unsupported format","Still playing","Unprepared header","Device is synchronous"};
        const char *msg=a[0]<12 ? errors[a[0]] : a[0]-32<4 ? wave_errors[a[0]-32] : NULL;
        if (!msg) return 9;
        if (!a[1] || !a[2]) return 11;
        int wide=api==A_waveOutGetErrorTextW || api==A_waveInGetErrorTextW;
        u32 n=(u32)strlen(msg);
        if (n>=a[2]) n=a[2]-1;
        for (u32 i=0;i<=n;++i) {
            u32 ch=i==n ? 0 : (u8)msg[i];
            if (wide) wr16(a[1]+2*i,ch); else wr8(a[1]+i,ch);
        }
        return 0;
    }
    if (api==A_waveInGetNumDevs) return 0;
    if (api==A_waveInOpen || api==A_waveInGetDevCapsW || api==A_waveInGetDevCapsA) return 2;
    if (api>=A_waveInAddBuffer && api<=A_waveInUnprepareHeader) return 5;
    if (api==A_waveOutGetVolume) {
        if (a[0] && a[0]!=UINT32_MAX && a[0]!=wave.id) return 2;
        if (!a[1]) return 11;
        return w_mixer(api,a);
    }
    if (api==A_waveOutGetID) {
        if (!wave.id || wave.id!=a[0]) return 5;
        if (!a[1]) return 11;
        wr32(a[1],0); return 0;
    }
    if (api==A_waveOutGetNumDevs) return 1;
    if (api==A_waveOutMessage) return 8; /* MMSYSERR_NOTSUPPORTED */
    if (api==A_waveOutGetDevCapsA || api==A_waveOutGetDevCapsW) {
        if (a[0] && a[0]!=UINT32_MAX && a[0]!=wave.id) return 2;
        if (!a[1] || !a[2]) return 11;
        if (api==A_waveOutGetDevCapsW) {
            u8 wide[84]={1,0,1,0,0,1};
            memcpy(wide+8,L"Virtual Speakers",34);
            wide[72]=255; wide[73]=15; wide[76]=2; wide[80]=12;
            u32 bytes=a[2]<84 ? a[2] : 84;
            memcpy(w_ptr(a[1],bytes,1),wide,bytes); return 0;
        }
        u8 caps[52]={1,0,1,0,0,1};
        memcpy(caps+8,"Virtual Speakers",17);
        caps[40]=255; caps[41]=15; caps[44]=2; caps[48]=12;
        u32 n=a[2]<52 ? a[2] : 52;
        memcpy(w_ptr(a[1],n,1),caps,n); return 0;
    }
    if (api==A_waveOutOpen) return open_wave(a);
    if (!wave.id || a[0]!=wave.id) return 5;
    if (api==A_waveOutPause || api==A_waveOutRestart) { wave.paused=api==A_waveOutPause; return 0; }
    if (api==A_waveOutSetVolume) return w_mixer(api,a);
    if (api==A_waveOutReset) {
        wave.paused=0;
        for (u32 n=wave.count;n && wave.count;--n) complete();
        return 0;
    }
    if (api==A_waveOutClose) {
        if (wave.count) return PLAYING;
        notify(0x3bc,0);
        memset(&wave,0,sizeof wave); return 0;
    }
    u32 p=a[1];
    if (!p || a[2]<32 || !w_span(p,32,1)) return 11;
    u32 flags=rd32(p+16);
    if (flags&INQUEUE) return PLAYING;
    if (api==A_waveOutUnprepareHeader) {
        wr32(p+16,flags&~(u32)PREPARED); return 0;
    }
    u32 data=rd32(p),size=rd32(p+4);
    if (!size || size%(wave.channels*wave.bits/8) || !w_span(data,size,0)) return 11;
    if (api==A_waveOutPrepareHeader) { wr32(p+16,flags|PREPARED); return 0; }
    if (!(flags&PREPARED)) return UNPREPARED;
    if (flags&12) return 8;
    if (wave.count==64) return PLAYING;
    wave.queue[(wave.head+wave.count++)%64]=(Block){p,data,size,0};
    wr32(p+16,(flags&~(u32)DONE)|INQUEUE);
    return 0;
}

int w_wave_mix(s32 mix[][2],u32 n)
{
    if (!wave.count || wave.paused) return 0;
    for (u32 i=0;i<n && wave.count;++i) {
        Block *b=wave.queue+wave.head;
        for (u32 ch=0;ch<2;++ch) {
            u32 p=b->data+b->at+(ch%wave.channels)*(wave.bits/8);
            mix[i][ch]+=wave.bits==8 ? ((s32)rd8(p)-128)*256 : (s16)rd16(p);
        }
        b->at+=wave.channels*wave.bits/8;
        if (b->at==b->size) complete();
    }
    return 1;
}
