/* A virtual speakers destination with wave and CD sources. Win32 layout
 * is fixed even when the host uses 64-bit handles and DWORD_PTRs. */
#include "w32_history.h"
#include "w32_packs.h"

enum { MIX=0x47000001, VOLUME=0x50030001 };
static u32 volume[3][2]={{65535,65535},{65535,65535},{65535,65535}},opened;

void w_state_mixer(Snapshot *s)
{
    SAVE(opened);
    SAVE(volume);
}

/* Speakers and wave volume are cascaded. Keep CD volume separate, and
 * never change the system mixer. The result is unsigned 16.16. */
u32 w_wave_gain(u32 channel)
{
    const u64 scale=65535ull*65535;
    return (u32)(((u64)volume[0][channel]*volume[1][channel]*65536+scale/2)/scale);
}

static u32 line(u32 p,u32 query)
{
    static const u32 types[]={4,0x1008,0x1005};
    static const char *names[]={"Speakers","Wave","CD"};
    if (!p || rd32(p)!=168) return 11;
    u32 id=0;
    switch (query) {
    case 0: if (rd32(p+4)) return 1024; break;
    case 1:
        if (rd32(p+4) || rd32(p+8)>1) return 1024;
        id=1+rd32(p+8); break;
    case 2: id=rd32(p+12)-1; break;
    case 3: while (id<3 && types[id]!=rd32(p+24)) ++id; break;
    default: return 11;
    }
    if (id>=3) return 1024;
    memset(w_ptr(p+4,164,1),0,164);
    wr32(p+8,id ? id-1 : UINT32_MAX); wr32(p+12,id+1);
    wr32(p+16,id ? 0x80000001u : 1); wr32(p+24,types[id]);
    wr32(p+28,2); wr32(p+32,id ? 0 : 2); wr32(p+36,1);
    memcpy(w_ptr(p+40,16,1),names[id],strlen(names[id]));
    memcpy(w_ptr(p+56,64,1),names[id],strlen(names[id]));
    if (id==1) wr32(p+120,1);
    return 0;
}

static u32 controls(u32 p,u32 query)
{
    if (!p || rd32(p)!=24 || rd32(p+16)!=148 || !rd32(p+12)) return 11;
    u32 id=rd32(p+(query==1 ? 8 : 4)),c=rd32(p+20);
    if (!id || id>3 || !c || (query==2 && rd32(p+8)!=VOLUME)) return 1025;
    memset(w_ptr(c,148,1),0,148);
    wr32(c,148); wr32(c+4,id); wr32(c+8,VOLUME);
    memcpy(w_ptr(c+20,7,1),"Volume",7); memcpy(w_ptr(c+36,7,1),"Volume",7);
    wr32(c+104,65535); wr32(c+124,65536);
    wr32(p+12,1);
    return 0;
}

u32 w_mixer(WApi api,const u32 *a)
{
    if (api==A_waveOutGetVolume) { wr32(a[1],volume[1][0]|(volume[1][1]<<16)); return 0; }
    if (api==A_waveOutSetVolume) { volume[1][0]=a[1]&65535; volume[1][1]=a[1]>>16; return 0; }
    if (api==A_mixerGetNumDevs) return 1;
    if (api==A_mixerOpen) {
        if (!a[0] || a[1]) return 2;
        ++opened; wr32(a[0],MIX); return 0;
    }
    if (a[0] && (a[0]!=MIX || !opened)) return 5;
    u32 p=a[1],query=a[2]&15;
    switch (api) {
    case A_mixerClose:
        if (!a[0]) return 5;
        --opened; return 0;
    case A_mixerGetDevCapsA:
        if (!p || a[2]<48) return 11;
        memset(w_ptr(p,48,1),0,48);
        memcpy(w_ptr(p+8,13,1),"Virtual Wave",13); wr32(p+44,1); return 0;
    case A_mixerGetLineInfoA: return line(p,query);
    case A_mixerGetLineControlsA: return controls(p,query);
    default: {
        if (!p || rd32(p)!=24 || rd32(p+16)!=4) return 11;
        u32 id=rd32(p+4)-1,n=rd32(p+8),v=rd32(p+20);
        if (id>=3 || !n || n>2 || !v || query) return 1025;
        for (u32 i=0;i<n;++i) {
            if (api==A_mixerSetControlDetails) volume[id][i]=rd32(v+4*i)&65535;
            else wr32(v+4*i,volume[id][i]);
        }
        if (n==1 && api==A_mixerSetControlDetails) volume[id][1]=volume[id][0];
        return 0;
    }
    }
}
