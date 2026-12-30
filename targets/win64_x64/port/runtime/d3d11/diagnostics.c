/* Standalone diagnostics need neither a device nor a graphics context. */
#define COBJMACROS
#include "extensions.h"
#include <windows.h>
struct ID3D10Effect;
#include <d3dcompiler.h>
#pragma comment(lib,"d3dcompiler.lib")
typedef struct Markers {u32 depth[WORKERS64+1];u64 blobs[128];} Markers;
static u64 method(Machine *m,Markers *s)
{
    u64 a=A(0);
    u32 k=(u32)((m->cpu.rip-BLOBPROC)/8);
    for(int i=0;a && i<128;i++) if(s->blobs[i]==a){
        if(k==3) return a+64;
        if(k==4) return GET(a+16,8);
        if(!k){
            if(!A(2)) return 0x80004003u;
            PUT(A(2),8,0);
            static const u8 unknown[16]={0,0,0,0,0,0,0,0,0xc0,0,0,0,0,0,0,0x46};
            static const u8 blob[16]={8,0xfb,0xa5,0x8b,0x95,0x51,0xe2,0x40,0xac,0x58,0x0d,0x98,0x9c,0x3a,1,2};
            if(!A(1) || (memcmp(R(A(1),16),unknown,16) && memcmp(R(A(1),16),blob,16))) return 0x80004002u;
            PUT(A(2),8,a);
        }
        u32 refs=(u32)GET(a+8,4)+(k==2?UINT32_MAX:1);
        PUT(a+8,4,refs);
        if(!refs){s->blobs[i]=0;w_free(m,a);}
        return k?refs:0;
    }
    return 0x80070057u;
}
u64 w_diagnostics(Machine *m,const char *name)
{
    Markers *s=extension(m,X_MARKERS,sizeof *s);
    if(!s) return 0x8007000eu;
    if(IS("@dispatch")) return method(m,s);
    u32 *level=s->depth+m->working;
    if(IS("D3DPERF_BeginEvent")) return (*level)++;
    if(IS("D3DPERF_EndEvent")) return *level?--*level:BAD64;
    if(!A(4)) return 0x80004003u;
    PUT(A(4),8,0);
    if(!A(0) || !A(1) || A(1)>64ull*1024*1024) return 0x80070057u;
    u32 i=0;
    while(i<128 && s->blobs[i]) i++;
    if(i==128) return 0x8007000eu;
    ID3DBlob *blob=NULL;
    HRESULT hr=D3DDisassemble(R(A(0),A(1)),A(1),U(2),A(3)?STR(A(3)):NULL,&blob);
    if(FAILED(hr)) return (u32)hr;
    u64 n=ID3D10Blob_GetBufferSize(blob),p=w_alloc(m,64+n);
    if(p) memcpy(M(p+64,n),ID3D10Blob_GetBufferPointer(blob),n);
    ID3D10Blob_Release(blob);
    if(!p) return 0x8007000eu;
    PUT(p,8,p+24);PUT(p+8,4,1);PUT(p+16,8,n);
    for(u32 j=0;j<5;j++) PUT(p+24+8*j,8,BLOBPROC+8*j);
    s->blobs[i]=p;PUT(A(4),8,p);return 0;
}
