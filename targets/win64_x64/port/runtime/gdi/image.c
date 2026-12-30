/* GDI+ bitmaps for guest code. Pixels are guest memory. The host library is
   only the codec, given copied bytes, so decoded pixels match the original. */
#include "w64.h"
#include <windows.h>
#include <objidl.h>

enum { MAGIC=0x42494447,WIDTH=4,HEIGHT=8,STRIDE=12,FORMAT=16,PIXELS=24,ARGB=0x26200a,RGB32=0x22009 };
typedef struct BitmapData64 { UINT width,height;INT stride,format;void *scan;UINT_PTR reserved; } BitmapData64;
typedef struct Startup64 { UINT32 version;void *callback;BOOL thread,codecs; } Startup64;
typedef IStream *(WINAPI *MemStream)(const BYTE *,UINT);
typedef int (WINAPI *Start)(ULONG_PTR *,const Startup64 *,void *);
typedef int (WINAPI *FromStream)(IStream *,void **);
typedef int (WINAPI *Extent)(void *,UINT *);
typedef int (WINAPI *Lock)(void *,const INT *,UINT,INT,BitmapData64 *);
typedef int (WINAPI *Unlock)(void *,BitmapData64 *);
typedef int (WINAPI *Drop)(void *);
typedef int (WINAPI *FromScan)(INT,INT,INT,INT,BYTE *,void **);
typedef int (WINAPI *Save)(void *,IStream *,const CLSID *,const void *);
static struct {
    int ready;
    MemStream memory;FromStream open;Extent width,height;Lock lock;Unlock unlock;
    Drop drop;FromScan scan;Save save;
} gdip;

typedef void (*Any)(void);
static int host(void)
{
    if(gdip.ready) return gdip.ready>0;
    gdip.ready=-1;
    HMODULE lib=LoadLibraryExW(L"gdiplus.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    HMODULE shell=LoadLibraryExW(L"shlwapi.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!lib || !shell) return 0;
    Start start=(Start)(Any)GetProcAddress(lib,"GdiplusStartup");
    gdip.memory=(MemStream)(Any)GetProcAddress(shell,MAKEINTRESOURCEA(12));
    gdip.open=(FromStream)(Any)GetProcAddress(lib,"GdipCreateBitmapFromStream");
    gdip.width=(Extent)(Any)GetProcAddress(lib,"GdipGetImageWidth");
    gdip.height=(Extent)(Any)GetProcAddress(lib,"GdipGetImageHeight");
    gdip.lock=(Lock)(Any)GetProcAddress(lib,"GdipBitmapLockBits");
    gdip.unlock=(Unlock)(Any)GetProcAddress(lib,"GdipBitmapUnlockBits");
    gdip.drop=(Drop)(Any)GetProcAddress(lib,"GdipDisposeImage");
    gdip.scan=(FromScan)(Any)GetProcAddress(lib,"GdipCreateBitmapFromScan0");
    gdip.save=(Save)(Any)GetProcAddress(lib,"GdipSaveImageToStream");
    ULONG_PTR token;
    Startup64 input={1,NULL,FALSE,FALSE};
    if(!start || !gdip.memory || !gdip.open || !gdip.width || !gdip.height || !gdip.lock ||
       !gdip.unlock || !gdip.drop || !gdip.scan || !gdip.save || start(&token,&input,NULL)) return 0;
    gdip.ready=1;return 1;
}

static u64 bitmap(Machine *m,u32 w,u32 h,u32 format)
{
    if(!w || !h || w>32768 || h>32768) return 0;
    u64 a=w_alloc(m,64),pixels=w_alloc(m,4ull*w*h);
    if(!a || !pixels){w_free(m,a);w_free(m,pixels);return 0;}
    PUT(a,4,MAGIC);PUT(a+WIDTH,4,w);PUT(a+HEIGHT,4,h);PUT(a+STRIDE,4,4*w);
    PUT(a+FORMAT,4,format);PUT(a+PIXELS,8,pixels);
    return a;
}

static u32 decode(Machine *m,u64 stream,u64 out)
{
    u64 n=0;
    const u8 *bytes=w_stream_rest(m,stream,&n);
    if(!out || !bytes || n>0x7fffffff) return 2;
    PUT(out,8,0);
    if(!host()) return 1;
    IStream *memory=gdip.memory(bytes,(UINT)n);
    if(!memory) return 3;
    void *image=NULL;
    UINT w=0,h=0;
    int err=gdip.open(memory,&image);
    if(!err) err=gdip.width(image,&w);
    if(!err) err=gdip.height(image,&h);
    u64 a=err?0:bitmap(m,w,h,ARGB);
    if(!err && !a) err=3;
    if(!err){
        BitmapData64 data={w,h,(INT)(4*w),ARGB,M(GET(a+PIXELS,8),4ull*w*h),0};
        INT rect[4]={0,0,(INT)w,(INT)h};
        err=gdip.lock(image,rect,1|4,ARGB,&data); /* Read into the caller's buffer. */
        if(!err) err=gdip.unlock(image,&data);
    }
    if(image) gdip.drop(image);
    memory->lpVtbl->Release(memory);
    if(err){if(a){w_free(m,GET(a+PIXELS,8));w_free(m,a);}return (u32)err;}
    PUT(out,8,a);return 0;
}

static u32 encode(Machine *m,u64 a,u64 stream,u64 clsid)
{
    u64 unused;
    if(!clsid || !host()) return 2;
    (void)w_stream_rest(m,stream,&unused);
    u32 w=(u32)GET(a+WIDTH,4),h=(u32)GET(a+HEIGHT,4);
    CLSID id;
    memcpy(&id,R(clsid,16),16);
    IStream *memory=gdip.memory(NULL,0);
    void *image=NULL;
    if(!memory) return 3;
    int err=gdip.scan((INT)w,(INT)h,(INT)(4*w),(INT)GET(a+FORMAT,4),M(GET(a+PIXELS,8),4ull*w*h),&image);
    if(!err) err=gdip.save(image,memory,&id,NULL);
    LARGE_INTEGER zero={0};
    memory->lpVtbl->Seek(memory,zero,STREAM_SEEK_SET,NULL);
    u8 part[16384];
    ULONG got=0;
    while(!err && SUCCEEDED(memory->lpVtbl->Read(memory,part,sizeof part,&got)) && got)
        if(!w_stream_write(m,stream,part,got)) err=3;
    if(image) gdip.drop(image);
    memory->lpVtbl->Release(memory);
    return (u32)err;
}

/* The three encoders every Windows version carries. The CLSIDs differ in one byte. */
static u32 encoders(Machine *m,u32 count,u32 size,u64 out)
{
    static const struct { u8 id;const wchar_t *mime,*ext; } list[]={
        {0,L"image/bmp",L"*.BMP"},{1,L"image/jpeg",L"*.JPG;*.JPEG"},{6,L"image/png",L"*.PNG"}};
    static const u8 clsid[16]={0,0xf4,0x7c,0x55,4,0x1a,0xd3,0x11,0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e};
    if(count!=3 || size!=3*(104+80) || !out) return 2;
    memset(M(out,size),0,size);
    for(u32 i=0;i<3;i++){
        u64 row=out+104*i,text=out+312+80*i;
        memcpy(M(row,16),clsid,16);PUT(row,1,list[i].id);
        memcpy(M(text,40),list[i].mime,2*(wcslen(list[i].mime)+1));
        memcpy(M(text+40,40),list[i].ext,2*(wcslen(list[i].ext)+1));
        PUT(row+32,8,text);PUT(row+48,8,text);PUT(row+56,8,text+40);PUT(row+64,8,text);
        PUT(row+72,4,0x10001|(1u<<2));PUT(row+76,4,1);
    }
    return 0;
}

u64 w_gdiplus(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("GdipAlloc")) return w_alloc(m,a);
    if(IS("GdipFree")){w_free(m,a);return 0;}
    if(IS("GdiplusStartup")){PUT(a,8,1);return 0;}
    if(IS("GdiplusShutdown")) return 0;
    if(IS("GdipCreateBitmapFromStream")) return decode(m,a,b);
    if(IS("GdipGetImageEncodersSize")){PUT(a,4,3);PUT(b,4,3*(104+80));return 0;}
    if(IS("GdipGetImageEncoders")) return encoders(m,U(0),U(1),c);
    if(IS("GdipCreateBitmapFromScan0")){
        u32 format=U(3),w=U(0),h=U(1),stride=U(2);
        u64 scan=A(4);
        if(format!=ARGB && format!=RGB32) return 6;
        u64 made=bitmap(m,w,h,format);
        if(!A(5) || !made) return made?2:3;
        if(scan) for(u32 y=0;y<h;y++)
            memcpy(M(GET(made+PIXELS,8)+4ull*w*y,4ull*w),R(scan+(u64)stride*y,4ull*w),4ull*w);
        PUT(A(5),8,made);return 0;
    }
    if(!a || GET(a,4)!=MAGIC) return 2;
    u32 w=(u32)GET(a+WIDTH,4),h=(u32)GET(a+HEIGHT,4);
    if(IS("GdipGetImageWidth")){PUT(b,4,w);return 0;}
    if(IS("GdipGetImageHeight")){PUT(b,4,h);return 0;}
    if(IS("GdipDisposeImage")){PUT(a,4,0);w_free(m,GET(a+PIXELS,8));w_free(m,a);return 0;}
    if(IS("GdipCloneImage")){
        u64 made=bitmap(m,w,h,(u32)GET(a+FORMAT,4));
        if(!made) return 3;
        memcpy(M(GET(made+PIXELS,8),4ull*w*h),R(GET(a+PIXELS,8),4ull*w*h),4ull*w*h);
        PUT(b,8,made);return 0;
    }
    if(IS("GdipBitmapLockBits")){
        u32 r[4]={0,0,w,h},format=U(3);
        u64 out=A(4);
        if(b) memcpy(r,R(b,16),16);
        if(r[0]>w || r[2]>w-r[0] || r[1]>h || r[3]>h-r[1] || !out) return 2;
        if((format!=ARGB && format!=RGB32) || (U(2)&4)) return 6;
        PUT(out,4,r[2]);PUT(out+4,4,r[3]);PUT(out+8,4,4*w);PUT(out+12,4,format);
        PUT(out+16,8,GET(a+PIXELS,8)+4ull*(r[1]*(u64)w+r[0]));PUT(out+24,8,0);return 0;
    }
    if(IS("GdipBitmapUnlockBits")) return 0;
    if(IS("GdipSaveImageToStream")) return encode(m,a,b,c);
    return 6;
}
