/* Synthetic translated callback targets and guest COM vtables only. */
#include "w64.h"
#include <assert.h>

#define BASE 0x140000000ull
#define HITS (BASE+0x1800)
#define ARG(i,v) PUT(m->cpu.rsp+8+8*(i),8,v)
#define RUN(pack,n,a,b,c,d) call(m,w_##pack,#n,a,b,c,d)
#define MF(n,a,b,c,d) RUN(media_foundation,n,a,b,c,d)
#define STEAM(n,a,b) RUN(steam_offline,n,a,b,0,0)
#define PF(n,a,b,c) RUN(playfab_offline,n,a,b,c,0)
#define RPC(n,a,b) RUN(presence_offline,n,a,b,0,0)
#define COM(a,k,b,c,d) w_call(m,GET(GET(a,8)+8*(k),8),a,b,c,d)
#define CHECK(x) assert((x)==0)
static Machine machine;
static u8 image[0x4000];

static u64 call(Machine *m,Service handler,const char *name,u64 a,u64 b,u64 c,u64 d)
{
    m->cpu.rcx=a;m->cpu.rdx=b;m->cpu.r8=c;m->cpu.r9=d;
    return handler(m,name);
}
static X64_PART callback(X64Cpu *c)
{
    Machine *m=c->context;
    u64 id=(c->rip-BASE-0x1000)/16;
    if(id==1) assert(GET(c->rdx,4)==3 && !GET(c->rdx+4,1));
    if(id==2) assert(c->rcx==1 && !strcmp(STR(c->rdx),"Discord RPC offline"));
    if(id==3){
        u64 a=c->rdx,state=COM(a,7,0,0,0);
        if(state) id=GET(state+8,4);
        PUT(HITS+8*id,8,a);
        COM(a,1,0,0,0);
    }
    if(id==6) assert(!A(1) && !A(2) && A(3)==2 && !A(4) && !A(5));
    PUT(HITS,8,10*GET(HITS,8)+id);
    c->rax=0;c->rip=xpop(c,8);
}
static const WEntry code[]={{BASE+0x1010,callback},{BASE+0x1020,callback},{BASE+0x1030,callback},
                            {BASE+0x1060,callback},{BASE+0x1070,callback}};
static const WSection sections[]={{0x1000,sizeof image,0xc0000040}};
static const u32 callbacks[]={0};
static const WModule modules[]={{.name="sdk.exe",.length=sizeof image,.callbacks=callbacks}};
static const WImport imports[]={{0x1100,"MFStartup",w_media_foundation}};
const WProgram program={
    .base=BASE,.length=sizeof image,.sections=sections,.nsec=1,.modules=modules,.nmod=1,
    .code=code,.ncode=5,.imports=imports,.count=1,.arena_mib=32
};

static void offline(Machine *m,u64 p)
{
    u64 steam=p+64,handlers=p+120;
    PUT(steam,8,p+88);PUT(p+96,8,BASE+0x1010);
    STEAM(SteamAPI_RegisterCallback,steam,102);
    assert(GET(steam+8,1)==1 && GET(steam+12,4)==102);
    STEAM(SteamAPI_RegisterCallResult,steam,55);
    STEAM(SteamAPI_UnregisterCallResult,steam,55);
    assert(GET(steam+8,1)==1);
    CHECK(STEAM(SteamAPI_Init,0,0));
    STEAM(SteamAPI_UnregisterCallback,steam,0);
    STEAM(SteamAPI_RunCallbacks,0,0);
    assert(!GET(HITS,8) && !GET(steam+8,1));
    assert(STEAM(SteamInternal_SteamAPI_Init,0,p+512)==2 && GET(p+512,1)=='S');
    CHECK(STEAM(SteamInternal_FindOrCreateUserInterface,1,p+512));
    CHECK(STEAM(SteamAPI_GetHSteamUser,0,0));
    assert(STEAM(SteamInternal_ContextInit,p+600,0)==p+616 && !GET(p+616,8));
    STEAM(SteamAPI_RegisterCallback,steam,102);
    PUT(handlers+8,8,BASE+0x1020);
    RPC(Discord_Initialize,0,handlers);
    RPC(Discord_Initialize,0,0);
    RPC(Discord_RunCallbacks,0,0);
    assert(!GET(HITS,8));
    RPC(Discord_Initialize,0,handlers);
    assert(PF(PFMultiplayerInitialize,0,p,0)==0x80070057);
    CHECK(PF(PFMultiplayerInitialize,p+512,p,0));
    u64 h=GET(p,8);
    assert(h && PF(PFLobbyGetLobbyId,h,0,0)==0x80070006);
    assert(PF(PFMultiplayerSetEntityToken,h,0,0)==0x800704cf);
    ARG(5,p+16);PUT(p+16,8,1);
    assert(PF(PFMultiplayerJoinLobby,h,0,0)==0x800704cf && !GET(p+16,8));
    assert(PF(PFMultiplayerStartProcessingLobbyStateChanges,h,0,p+8)==0x80004003);
    assert(PF(PFMultiplayerFinishProcessingLobbyStateChanges,h,1,0)==0x80070057);
}
static void hardware(Machine *m,u64 p)
{
    u64 out=p+32;
    PUT(out,8,123);
    assert(call(m,w_directml,"directml#1",p,0,p,out)==0x887a0004 && !GET(out,8));
    assert(call(m,w_directml,"directml#1",0,0,p,out)==0x80070057);
    assert(call(m,w_video_io,"?dvpInitD3D11Device@@",p,0,0,0)==2);
    ARG(4,out+16);ARG(5,out+20);ARG(6,p);
    memset(M(out,24),0xff,24);
    assert(call(m,w_video_io,"?dvpGetRequiredConstantsD3D11Device@@",out,out+4,out+8,out+12)==2);
    assert(!GET(out,8) && !GET(out+16,8));
    assert(call(m,w_video_io,"?dvpCloseD3D11Device@@",p,0,0,0)==2);
    PUT(out,8,123);
    assert(RUN(profiling,GFSDK_Aftermath_DX11_CreateContextHandle,p,out,0,0)==0xbad00000);
    assert(!GET(out,8));
    assert(call(m,w_profiling,"?GetThreadHandle@tracy@@YAIXZ",0,0,0,0)==1);
    u64 a=call(m,w_profiling,"?rpmalloc@tracy@@YAPEAX_K@Z",32,0,0,0);
    assert(a);
    call(m,w_profiling,"?rpfree@tracy@@YAXPEAX@Z",a,0,0,0);
    call(m,w_profiling,"?rpfree@tracy@@YAXPEAX@Z",a,0,0,0);
    assert(GET(m->d.scratch+48,4)==6);
}

static u64 media(Machine *m,u64 p)
{
    u64 key=p+224,out=p+248,ptr=p+264;
    assert(MF(MFCreateSample,out,0,0,0)==0xc00d36b0);
    assert(MF(MFStartup,42,0,0,0)==0xc00d36e3);
    CHECK(w_call(m,IMPORT64,0x20070,0,0,0));
    CHECK(MF(MFFrameRateToAverageTimePerFrame,30,1,out,0));
    assert(GET(out,8)==333333);
    CHECK(MF(MFCreateMediaType,out,0,0,0));
    u64 type=GET(out,8);
    CHECK(COM(type,21,key,42,0));CHECK(COM(type,7,key,out,0));
    assert(GET(out,4)==42 && COM(type,8,key,out,0)==0xc00d36bd);
    CHECK(COM(type,26,key,p+512,6));
    ARG(4,ptr);
    m->cpu.rcx=type;m->cpu.rdx=key;m->cpu.r8=out;m->cpu.r9=5;
    assert(w_mf_method(m,15)==0xc00d36b1 && GET(ptr,4)==6);
    m->cpu.r9=6;CHECK(w_mf_method(m,15));
    assert(!memcmp(R(out,6),"Steam ",6));
    CHECK(COM(type,2,0,0,0));
    assert(COM(type,1,0,0,0)==0x80070057);
    CHECK(MF(MFCreateAlignedMemoryBuffer,32,63,out,0));
    u64 buf=GET(out,8);
    CHECK(COM(buf,3,ptr,out,out+4));
    u64 data=GET(ptr,8);
    assert(!(data&63) && GET(out,4)==32 && !GET(out+4,4));
    PUT(data,4,0xaabbccdd);
    CHECK(COM(buf,4,0,0,0));
    assert(COM(buf,4,0,0,0)==0xc00d36b2 && COM(buf,6,33,0,0)==0x80070057);
    CHECK(COM(buf,6,4,0,0));
    CHECK(MF(MFCreateSample,out,0,0,0));
    u64 sample=GET(out,8);
    CHECK(COM(sample,42,buf,0,0));assert(COM(buf,2,0,0,0)==1);
    CHECK(COM(sample,36,987,0,0));
    CHECK(COM(sample,45,out,0,0));assert(GET(out,4)==4);
    CHECK(MF(MFCreateMemoryBuffer,3,out,0,0));
    assert(COM(sample,46,GET(out,8),0,0)==0xc00d36b1);
    CHECK(MF(MFCreateSourceReaderFromURL,p+512,0,out,0));
    m->cpu.rcx=GET(out,8);m->cpu.rdx=0xfffffffcu;m->cpu.r8=0;m->cpu.r9=out;
    ARG(4,out+4);ARG(5,out+8);ARG(6,ptr);
    CHECK(w_mf_method(m,9));assert(GET(out+4,4)==2 && !GET(ptr,8));
    CHECK(MF(MFCreateMediaSession,0,out,0,0));
    u64 session=GET(out,8);
    CHECK(COM(session,14,out,0,0));
    u64 clock=GET(out,8);
    CHECK(COM(clock,13,100,0,0));m->d.ms+=10;
    CHECK(COM(clock,10,out,0,0));assert(GET(out,8)==100100);
    CHECK(COM(clock,15,0,0,0));m->d.ms+=10;
    CHECK(COM(clock,10,out,0,0));assert(GET(out,8)==100100);
    PUT(p+184,8,sample);return buf;
}

static u64 schedule(Machine *m,u64 p)
{
    u64 cb=p+312,vt=p+328,s1=p+400,s2=p+416,out=p+440;
    PUT(cb,8,vt);PUT(vt+32,8,BASE+0x1030);
    PUT(s1+8,4,4);PUT(s2+8,4,5);
    CHECK(MF(MFCreateEventQueue,out,0,0,0));
    u64 q=GET(out,8);
    assert(COM(q,3,1,out,0)==0xc00d3e80);
    CHECK(COM(q,4,cb,0,0));assert(COM(q,4,cb,0,0)==0xc00d36d9);
    ARG(4,0);
    m->cpu.rcx=q;m->cpu.rdx=105;m->cpu.r8=0;m->cpu.r9=0;
    CHECK(w_mf_method(m,7));
    CHECK(MF(MFPutWorkItem,0,cb,s1,0));
    CHECK(MF(MFCreateAsyncResult,0,cb,s2,out));
    CHECK(MF(MFPutWaitingWorkItem,p+456,0,GET(out,8),out+8));
    assert(GET(out+8,8) && !GET(HITS,8));
    return q;
}

static void asynchronous_reader(Machine *m,u64 p)
{
    static const u8 key[]={0xac,0xbe,0x3d,0x1e,0x43,0xbb,0x35,0x4c,0xb5,7,0xcd,0x64,0x44,0x64,0xc9,0x65};
    u64 cb=p+704,vt=p+720,out=p+800;
    PUT(cb,8,vt);PUT(vt+24,8,BASE+0x1060);PUT(vt+32,8,BASE+0x1070);
    CHECK(MF(MFCreateAttributes,out,1,0,0));
    u64 attrs=GET(out,8),id=w_copy(m,key,sizeof key);
    CHECK(COM(attrs,27,id,cb,0));
    CHECK(MF(MFCreateSourceReaderFromURL,p+512,attrs,out,0));
    u64 reader=GET(out,8);
    CHECK(COM(attrs,2,0,0,0));
    m->cpu.rcx=reader;m->cpu.rdx=0xfffffffcu;m->cpu.r8=0;m->cpu.r9=0;
    ARG(4,0);ARG(5,0);ARG(6,0);
    CHECK(w_mf_method(m,9));
    CHECK(w_mf_method(m,10)); /* cancels the first EOF */
    CHECK(w_mf_method(m,9));
    assert(COM(reader,2,0,0,0)==2);
    w_schedule(m,32);assert(GET(HITS,8)==1234576);
}

int main(void)
{
    Machine *m=&machine;
    assert(w_load(m,&program,image,BASE));
    m->steady=1;m->cpu.rsp-=512;
    u64 p=w_alloc(m,1024);
    offline(m,p);hardware(m,p);
    u64 buf=media(m,p),q=schedule(m,p),out=p+480;
    u32 size=w_size(m);
    u8 *before=malloc(size),*after=malloc(size);
    assert(before && after && w_checkpoint(m,before,0));
    FILE *state=fopen("checkpoint.bin","wb");
    assert(state && fwrite(before,1,size,state)==size && !fclose(state));
    for(int pass=0;pass<2;pass++){
        assert(!GET(HITS,8) && GET(p+72,1)==1);
        STEAM(SteamAPI_RunCallbacks,0,0);STEAM(SteamAPI_RunCallbacks,0,0);
        RPC(Discord_RunCallbacks,0,0);RPC(Discord_RunCallbacks,0,0);
        assert(GET(HITS,8)==12);
        STEAM(SteamAPI_Shutdown,0,0);assert(!GET(p+72,1));
        u64 h=GET(p,8);
        CHECK(PF(PFMultiplayerStartProcessingLobbyStateChanges,h,p+8,p+16));
        assert(!GET(p+8,4) && !GET(p+16,8));
        CHECK(PF(PFMultiplayerFinishProcessingLobbyStateChanges,h,0,0));
        CHECK(PF(PFMultiplayerUninitialize,h,0,0));
        assert(PF(PFMultiplayerUninitialize,h,0,0)==0x80070006);
        CHECK(COM(buf,3,out,0,0));assert(GET(GET(out,8),4)==0xaabbccdd);
        CHECK(COM(GET(p+184,8),35,out,0,0));assert(GET(out,8)==987);
        w_schedule(m,32);assert(GET(HITS,8)==1234);
        PUT(p+456,4,1);
        w_schedule(m,32);assert(GET(HITS,8)==12345 && !GET(p+456,4));
        w_schedule(m,32);assert(GET(HITS,8)==12345);
        u64 async=GET(HITS+24,8);
        CHECK(COM(q,5,async,out,0));
        u64 event=GET(out,8);
        CHECK(COM(event,33,out,0,0));assert(GET(out,4)==105);
        assert(COM(q,5,async,out,0)==0x80070057);
        assert(COM(event,2,0,0,0)==1);
        CHECK(COM(async,2,0,0,0));
        asynchronous_reader(m,p);
        CHECK(COM(q,9,0,0,0));assert(COM(q,3,1,out,0)==0xc00d3e85);
        CHECK(MF(MFShutdown,0,0,0,0));
        assert(w_restore(m,before,size) && w_size(m)==size && w_checkpoint(m,after,0));
        assert(!memcmp(before,after,size));
    }
    free(before);free(after);w_destroy(m);return 0;
}
