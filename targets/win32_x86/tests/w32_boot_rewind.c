/* Synthetic PE32 guest. No codec or game instructions are executed. */
#include "w32_fixture.h"
#include "w32_loader.h"
#include "w32_threads.h"

static u32 block_at(u32 fs)
{
    return rd32(rd32(fs+0x2c)+4*rd32(0x1050a0));
}

void xb_fn_00101030(XbCpu *c)
{
    u32 block=block_at(c->fs_base);
    u32 param=rd32(c->esp+4);
    CHECK(w_thread->tid==2 && block==rd32(param));
    CHECK(rd32(block)==0x6261 && !rd32(block+4) && !CALL(TlsGetValue,0));
    wr32(block+4,100);
    while (!rd32(param+4)) w_yield();
    CHECK(block_at(c->fs_base)==block && rd32(block+4)==166);
    wr32(block+4,0xf00d);
    w_abi(c,0,1);
}

/* Callback log resides entirely in rewindable guest memory. */
void xb_fn_00101040(XbCpu *c)
{
    u32 p=rd32(c->esp+12),seq=rd32(p),hdr=rd32(c->esp+16);
    CHECK(rd32(c->esp+4)==rd32(p+4) && !rd32(c->esp+20));
    CHECK(rd32(c->esp+8)==(!seq ? 0x3bbu : seq<=3 ? 0x3bdu : 0x3bcu));
    if (seq && seq<=3) {
        CHECK(hdr==p+32*seq && rd32(hdr+16)==3);
        CHECK(rd32(hdr+12)==0xfeed0000+seq);
    } else CHECK(!hdr && seq<=4);
    wr32(p,seq+1);
    w_abi(c,0,5);
}

static u32 audio(u32 p)
{
    memcpy(w_ptr(p+8,16,1),ARGS(0x10001,8000,16000,0x100002),16);
    CHECK(!CALL(waveInGetNumDevs,0));
    CHECK(!CALL(waveOutOpen,0,UINT32_MAX,p+8,0,0,1));
    CHECK(CALL(waveOutOpen,p+4,UINT32_MAX,p+8,0x102000,p,0x30000)==8);
    CHECK(!CALL(waveOutOpen,p+4,UINT32_MAX,p+8,0x101040,p,0x30000) && rd32(p)==1);
    u32 wave=rd32(p+4);
    CHECK(!CALL(waveOutPause,wave));
    for (u32 i=1;i<=3;++i) {
        u32 h=p+32*i;
        wr32(h,p+128); wr32(h+4,i==1 ? 16 : 512); wr32(h+12,0xfeed0000+i);
        memset(w_ptr(p+128,512,1),0x42,512);
        CHECK(!CALL(waveOutPrepareHeader,wave,h,32) && !CALL(waveOutWrite,wave,h,32));
        CHECK(rd32(h+16)==18 && CALL(waveOutUnprepareHeader,wave,h,32)==33);
    }
    CHECK(CALL(waveOutClose,wave)==33 && rd32(p)==1);
    CHECK(!CALL(waveOutRestart,wave));
    w_advance(1);
    CHECK(rd32(p)==2 && w_nonzero_samples && rd32(p+80)==18);
    CHECK(!CALL(waveOutPause,wave));
    return wave;
}

static void riff(void)
{
    u32 p=w_alloc(96),chunk=p+32,file=CALL(mmioOpenA,w_string("odd.wav"),0,0x10000);
    wr32(p+8,0x45564157);
    CHECK(file && !CALL(mmioDescend,file,p,0,0x20));
    CHECK(!CALL(mmioDescend,file,chunk,p,0) && rd32(chunk+4)==3);
    CHECK(CALL(mmioRead,file,p+64,3)==3 && !memcmp(w_ptr(p+64,3,0),"abc",3));
    CHECK(!CALL(mmioAscend,file,chunk,0) && CALL(mmioSeek,file,0,1)==24);
    wr32(chunk,0x61746164);
    CHECK(!CALL(mmioDescend,file,chunk,p,16) && rd32(chunk+4)==2);
    CHECK(CALL(mmioRead,file,p+64,2)==2 && rd16(p+64)==0x1234);
    CHECK(!CALL(mmioAscend,file,chunk,0) && CALL(mmioDescend,file,chunk,p,0)==265);
    CHECK(!CALL(mmioAscend,file,p,0) && !CALL(mmioClose,file,0));
}

static u32 view(const char *name,u32 offset,u32 size)
{
    u32 file=CALL(CreateFileA,w_string(name),0x80000000,1,0,3,0,0);
    CHECK(file!=UINT32_MAX);
    u32 map=CALL(CreateFileMappingA,file,0,2,0,0,0);
    u32 va=CALL(MapViewOfFile,map,4,0,offset,size);
    CHECK(va && CALL(CloseHandle,map) && CALL(CloseHandle,file));
    return va;
}

static u32 font_resource(void)
{
    u32 p=w_alloc(4),data=view("font.ttf",0,0);
    u32 gdi=CALL(LoadLibraryA,w_string("gdi32"));
    u32 add=CALL(GetProcAddress,gdi,w_string("AddFontMemResourceEx"));
    CHECK(add && CALL(GetProcAddress,gdi,w_string("RemoveFontMemResourceEx")));
    CHECK(!CALL(AddFontMemResourceEx,0,16,0,p) && !rd32(p));
    u32 token=CALL(AddFontMemResourceEx,data+4,rd32(data),0,p);
    CHECK(token && rd32(p) && CALL(UnmapViewOfFile,data));
    return token;
}

/* Synthetic memory-open ABI. The guest decoder retains the caller's
 * pointer after copying the eleven header words, with no host pointer. */
void xb_fn_18001000(XbCpu *c)
{
    u32 stream=rd32(c->esp+4),movie=w_alloc(48);
    CHECK(rd32(c->esp+8)==0x04000000 && rd32(stream)==0x694b4942);
    memcpy(w_ptr(movie,44,1),w_ptr(stream,44,0),44);
    wr32(movie+44,stream);
    w_abi(c,movie,2);
}

void xb_fn_18001010(XbCpu *c)
{
    u32 movie=rd32(c->esp+4),stream=rd32(movie+44);
    CHECK(rd32(movie+40)==10 && !memcmp(w_ptr(movie,44,0),w_ptr(stream,44,0),44));
    wr32(movie+44,0);
    w_abi(c,0,1);
}

void boot_rewind(u32 main_block)
{
    riff();
    u32 font=font_resource();
    /* An open media view, not the file or section handle, owns the bytes
     * handed to a memory-mode decoder until the caller releases the view. */
    u32 base=view("packed.bin",65536,65536+48),stream=base+65536-8;
    u32 dll=CALL(LoadLibraryA,w_string("binkw32"));
    u32 open=CALL(GetProcAddress,dll,w_string("_BinkOpen@8"));
    u32 close=CALL(GetProcAddress,dll,w_string("_BinkClose@4"));
    CHECK(dll && open && close && open==CALL(GetProcAddress,dll,39) && close==CALL(GetProcAddress,dll,16));
    u32 header=w_callback(open,ARGS(stream,0x04000000),2,0);
    CHECK(rd32(header+44)==stream && rd32(header+40)==10);
    u32 param=w_alloc(8),worker=CALL(CreateThread,0,0,0x101030,param,4,0);
    u32 other=block_at(threads[1].teb);
    CHECK(worker && other && other!=main_block && !rd32(other+4));
    wr32(param,other);
    CHECK(CALL(ResumeThread,worker)==1);
    do { w_yield(); } while (!rd32(other+4));
    CHECK(!CALL(SuspendThread,worker) && rd32(other+4)==100);
    u32 p=w_alloc(640),wave=audio(p);
    for (u32 i=1;i<=66;++i) {
        CHECK(block_at(w_thread->cpu.fs_base)==main_block && block_at(threads[1].teb)==other);
        CHECK(rd32(main_block+4)==122+i && rd32(other+4)==99+i);
        wr32(main_block+4,123+i); wr32(other+4,100+i);
        if (i==63) {
            CHECK(rd32(p)==2 && !CALL(waveOutRestart,wave));
            w_advance(2);
            CHECK(!CALL(waveOutReset,wave) && rd32(p)==4);
            for (u32 j=1;j<=3;++j) CHECK(!CALL(waveOutUnprepareHeader,wave,p+32*j,32));
            CHECK(!CALL(waveOutClose,wave) && rd32(p)==5);
            CHECK(CALL(RemoveFontMemResourceEx,font) && !CALL(RemoveFontMemResourceEx,font));
        }
        CHECK(!memcmp(w_ptr(stream,44,0),w_ptr(header,44,0),44));
        u32 pixels[]={rd32(main_block+4),rd32(other+4),rd32(p),rd32(stream+40)};
        w_present_dib(p,2,2,(const u8 *)pixels,NULL);
        w_park();
    }
    wr32(param+4,1);
    CHECK(CALL(ResumeThread,worker)==1 && !CALL(WaitForSingleObject,worker,10));
    CHECK(rd32(other+4)==0xf00d && rd32(main_block+4)==189 && CALL(TlsGetValue,0)==99);
    w_callback(close,&header,1,0);
    CHECK(!rd32(header+44) && CALL(FreeLibrary,dll));
    CHECK(CALL(CloseHandle,worker) && CALL(UnmapViewOfFile,base) && !w_span(stream,1,0));
}
