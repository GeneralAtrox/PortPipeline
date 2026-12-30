/* Synthetic callers only. The movie and mixer remain guest code in a real port. */
#include "w32_fixture.h"
#include "w32_packs.h"
#include "w32_history.h"

static void adpcm(u32 p,u32 pcm)
{
    /* One all-zero mono IMA block, predictor 0 and index 0. */
    u32 ima=w_alloc(20),hdr=w_alloc(84);
    wr32(ima,0x10011); wr32(ima+4,8000); wr32(ima+8,4055);
    wr32(ima+12,0x40100); wr32(ima+16,0x01f80002);
    CHECK(CALL(acmStreamOpen,p,0,ima,pcm,0,0,0,4)==512);
    wr16(ima+18,505);
    u32 err=CALL(acmStreamOpen,p,0,ima,pcm,0,0,0,4);
    if (err) {
        CHECK(err==512 || err==8 || err==6);
        fprintf(stderr,"IMA unavailable %u\n",err);
        return;
    }
    u32 h=rd32(p),data=w_alloc(256);
    CHECK(!CALL(acmStreamSize,h,256,p,0) && rd32(p)>=1010);
    u32 bytes=rd32(p),out=w_alloc(bytes);
    memset(w_ptr(out,bytes,1),0x55,bytes);
    wr32(hdr,84); wr32(hdr+12,data); wr32(hdr+16,256);
    wr32(hdr+28,out); wr32(hdr+32,bytes);
    CHECK(!CALL(acmStreamPrepareHeader,h,hdr,0) && !CALL(acmStreamConvert,h,hdr,0x30));
    CHECK(rd32(hdr+20)==256 && rd32(hdr+36)==1010);
    for (u32 i=0;i<1010;++i) CHECK(!rd8(out+i));
    CHECK(!CALL(acmStreamUnprepareHeader,h,hdr,0) && !CALL(acmStreamClose,h,0));
    fprintf(stderr,"IMA decoded 505 samples\n");
}

static u32 stream(u32 p,u32 hdr)
{
    static const char *const exports[]={"acmFormatSuggest","acmStreamOpen","acmStreamSize",
        "acmStreamPrepareHeader","acmStreamConvert","acmStreamUnprepareHeader","acmStreamClose"};
    u32 dll=CALL(LoadLibraryA,w_string("msacm32"));
    CHECK(dll);
    for (u32 i=0;i<7;++i) CHECK(CALL(GetProcAddress,dll,w_string(exports[i])));
    u32 src=w_alloc(18),dst=w_alloc(18);
    wr32(src,0x10001); wr32(src+4,8000); wr32(src+8,8000); wr32(src+12,0x80001);
    wr32(dst,0x10001); wr32(dst+4,8000); wr32(dst+8,16000); wr32(dst+12,0x100002);
    adpcm(p,dst);
    CHECK(CALL(acmFormatSuggest,0,src,UINT32_MAX,18,0)==11);
    CHECK(CALL(acmStreamOpen,UINT32_MAX,0,src,dst,0,0,0,4)==11);
    CHECK(!CALL(acmStreamOpen,0,0,src,dst,0,0,0,5));
    /* An ignored failed close must neither recycle the live handle nor
     * exhaust the original 32 slots. Clean up each header explicitly. */
    u32 handles[40],headers=w_alloc(40*84),data=w_alloc(48);
    for (u32 i=0;i<40;++i) {
        u32 q=headers+84*i;
        CHECK(!CALL(acmStreamOpen,p,0,src,dst,0,0,0,4));
        handles[i]=rd32(p);
        wr32(q,84); wr32(q+12,data); wr32(q+16,16); wr32(q+28,data+16); wr32(q+32,32);
        CHECK(!CALL(acmStreamPrepareHeader,handles[i],q,0));
        CHECK(!CALL(acmStreamConvert,handles[i],q,0) && rd32(q+36)==32);
        CHECK(CALL(acmStreamClose,handles[i],0)==11);
    }
    for (u32 i=0;i<40;++i) {
        CHECK(!CALL(acmStreamUnprepareHeader,handles[i],headers+84*i,0));
        CHECK(!CALL(acmStreamClose,handles[i],0));
    }
    CHECK(!CALL(acmStreamOpen,p,0,src,dst,0,0,0,4));
    u32 h=rd32(p);
    CHECK(CALL(acmStreamSize,h,16,UINT32_MAX,0)==11);
    CHECK(!CALL(acmStreamSize,h,32,p,1) && rd32(p)==16);
    CHECK(CALL(acmStreamPrepareHeader,h,UINT32_MAX,0)==11);
    wr32(hdr,84); wr32(hdr+12,w_alloc(16)); wr32(hdr+16,16);
    wr32(hdr+28,UINT32_MAX); wr32(hdr+32,32);
    CHECK(CALL(acmStreamPrepareHeader,h,hdr,0)==11);
    wr32(hdr+28,w_alloc(32));
    CHECK(CALL(acmStreamConvert,h,hdr,0)==514);
    CHECK(!CALL(acmStreamPrepareHeader,h,hdr,0) && CALL(acmStreamClose,h,0)==11);
    return h;
}

/* Synthetic stdcall exports mirror the older DLL's ordinals. The sound
 * callback borrows the mixer device and inspects its 96-byte DSCAPS. */
void xb_fn_10001000(XbCpu *c)
{
    u32 ds=rd32(c->esp+8);
    w_abi(c,w_callback(rd32(c->esp+4),&ds,1,0),2);
}

void xb_fn_10001010(XbCpu *c)
{
    u32 ds=rd32(c->esp+4),p=w_alloc(96);
    wr32(p,96);
    CHECK(!METHOD(ds,4,p) && rd32(p)==96 && w_lookup_object(ds)->refs==1);
    w_abi(c,1,1);
}

void xb_fn_10001020(XbCpu *c)
{
    u32 name=rd32(c->esp+4);
    CHECK(rd32(c->esp+8)==0x08080000);
    u32 file=CALL(CreateFileA,name,0x80000000,1,0,3,0,0);
    CHECK(file!=UINT32_MAX);
    u32 map=CALL(CreateFileMappingA,file,0,2,0,0,0);
    u32 view=CALL(MapViewOfFile,map,4,0,0,0);
    CHECK(view && CALL(CloseHandle,map) && CALL(CloseHandle,file));
    w_abi(c,view,2);
}

void xb_fn_10001030(XbCpu *c)
{
    u32 view=rd32(c->esp+4),pixels=rd32(c->esp+8),pitch=rd32(c->esp+12);
    CHECK(rd32(view)==0x694b4942 && pitch==12 && rd32(c->esp+16)==2);
    CHECK(!rd32(c->esp+20) && !rd32(c->esp+24) && rd32(c->esp+28)==7);
    for (u32 row=0;row<2;++row) {
        u32 dst=pixels+row*pitch;
        memcpy(w_ptr(dst,8,1),w_ptr(view+4+row*8,8,0),8);
        CHECK(!rd32(dst+8));
    }
    w_abi(c,0,7);
}

void xb_fn_10001040(XbCpu *c)
{
    u32 view=rd32(c->esp+4);
    CHECK(rd32(view)==0x694b4942 && CALL(UnmapViewOfFile,view));
    w_abi(c,0,1);
}

static void play_pcm(u32 hdr)
{
    u32 out=w_alloc(4),fmt=w_alloc(16),wavehdr=w_alloc(32);
    memcpy(w_ptr(fmt,16,1),ARGS(0x10001,8000,16000,0x100002),16);
    CHECK(!CALL(waveOutOpen,out,UINT32_MAX,fmt,0,0,0));
    u32 wave=rd32(out);
    wr32(wavehdr,rd32(hdr+28)); wr32(wavehdr+4,rd32(hdr+36));
    CHECK(!CALL(waveOutPrepareHeader,wave,wavehdr,32) && !CALL(waveOutWrite,wave,wavehdr,32));
    w_advance(2);
    CHECK(w_nonzero_samples && !CALL(waveOutUnprepareHeader,wave,wavehdr,32));
    CHECK(!CALL(waveOutClose,wave));
}

/* The caller holds the mapped stream and destination through decoder
 * close. The guest sound provider retains a reference to the shared DS. */
void movie_rewind(u32 p)
{
    u32 dll=CALL(LoadLibraryA,w_string("binkw32.dll"));
    u32 sound=CALL(GetProcAddress,dll,35),setup=CALL(GetProcAddress,dll,49);
    u32 open=CALL(GetProcAddress,dll,34),copy=CALL(GetProcAddress,dll,18),close=CALL(GetProcAddress,dll,16);
    CHECK(dll && sound && setup && open && copy && close);
    CHECK(!CALL(DirectSoundCreate,0,p,0));
    u32 ds=rd32(p),desc=w_alloc(20);
    wr32(desc,20); wr32(desc+4,1);
    CHECK(w_callback(setup,ARGS(sound,ds),2,0));
    u32 view=w_callback(open,ARGS(w_string("D:\\sample.bin"),0x08080000),2,0);
    CHECK(!METHOD(ds,3,desc,p,0));
    u32 buffer=rd32(p);
    u32 hdr=w_alloc(84),h=stream(p,hdr),pixels=w_alloc(24),values=w_alloc(8);
    /* Restore a live prepared handle after it has been closed. */
    Snapshot state={0};
    w_state_acm(&state); w_state_mem(&state);
    CHECK(!CALL(acmStreamUnprepareHeader,h,hdr,0) && !CALL(acmStreamClose,h,0));
    state.load=1; state.at=0;
    w_state_acm(&state); w_state_mem(&state);
    CHECK(rd32(hdr+4)==0x20000);
    free(state.bytes);
    CHECK(CALL(VirtualProtect,0x106040,17,4,p));
    for (u32 i=1;i<=66;++i) {
        CHECK(rd32(view)==0x694b4942 && w_lookup_object(ds)->refs==2);
        u32 addr=values+4*(i&1);
        if (i>1) CHECK(rd32(0x10604c)==(values+4*((i-1)&1)));
        wr32(addr,0x202000+i);
        w_callback(0x105020,&addr,1,1);
        for (u32 j=0;j<4;++j) CHECK(rd32(0x105084+32*j)==addr);
        CHECK(w_callback(0x106040,NULL,0,0)==0x202000+i);
        CHECK(rd32(0x10604c)==addr && !w_code_page(0x105020));
        if (i==63) {
            CHECK(!CALL(acmStreamConvert,h,hdr,0x30) && rd32(hdr+20)==16 && rd32(hdr+36)==32);
            CHECK(rd16(rd32(hdr+28))==0x8000);
            play_pcm(hdr);
            CHECK(!CALL(acmStreamUnprepareHeader,h,hdr,0) && !CALL(acmStreamClose,h,0));
            CHECK(CALL(acmStreamClose,h,0)==5);
        }
        CHECK(!w_callback(copy,ARGS(view,pixels,12,2,0,0,7),7,0));
        wr32(pixels,rd32(addr)); wr32(pixels+4,rd32(hdr+36));
        u32 frame[]={rd32(pixels),rd32(pixels+4),rd32(pixels+12),rd32(pixels+16)};
        w_present_dib(pixels,2,2,(const u8 *)frame,NULL);
        w_park();
    }
    w_callback(close,&view,1,0);
    CHECK(!w_span(view,1,0) && CALL(FreeLibrary,dll));
    CHECK(!ZERO(buffer,2) && ZERO(ds,2)==0 && !w_lookup_object(ds));
}
