/* Format negotiation with a renderer filter the guest supplies itself. The
 * clip stays virtual, so no sample is ever delivered, but the guest's
 * SetMediaType must see the real picture size before it lays out a frame.
 * The pin is disconnected again at once: guest and graph then own nothing of
 * each other and either may be released first. */
#include <windows.h>
#include <stdio.h>
#include <dshow.h>
#include "w32_packs.h"
#include "w32_files.h"

enum { F_ADDREF=1, F_RELEASE=2, F_ENUM=10, E_NEXT=3, P_RECEIVE=4, P_DISCONNECT=5, P_DIRECTION=9 };

static u32 method(u32 self,u32 slot,u32 p,u32 q,u32 r,u32 count)
{
    u32 args[]={self,p,q,r};
    return w_callback(rd32(rd32(self)+4*slot),args,count+1,0);
}

/* Dimensions from the ASF stream properties object of the video stream. */
static int measure(const char *name,u32 size[2])
{
    static const u8 video[16]={0xc0,0xef,0x19,0xbc,0x4d,0x5b,0xcf,0x11,0xa8,0xfd,0,0x80,0x5f,0x5c,0x44,0x2b};
    WPath path;
    FILE *f=NULL;
    u8 head[16384];
    if (!w_path(&path,name,0) || !w_safe(path.media,0) || fopen_s(&f,path.media,"rb")) return 0;
    size_t n=fread(head,1,sizeof head,f);
    fclose(f);
    for (size_t i=0;i+62<=n;++i) if (!memcmp(head+i,video,16)) {
        memcpy(size,head+i+54,8);
        return size[0] && size[1] && size[0]<=4096 && size[1]<=4096;
    }
    return 0;
}

static u32 input_pin(u32 filter,u32 out)
{
    if (method(filter,F_ENUM,out,0,0,1) || !rd32(out)) return 0;
    u32 list=rd32(out),pin=0;
    while (!pin && !method(list,E_NEXT,1,out,0,3)) {
        pin=rd32(out);
        if (!method(pin,P_DIRECTION,out,0,0,1) && rd32(out)==PINDIR_INPUT) break;
        method(pin,F_RELEASE,0,0,0,0);
        pin=0;
    }
    method(list,F_RELEASE,0,0,0,0);
    return pin;
}

void w_movie_filter(WMovie *s,u32 filter)
{
    if (filter && w_lookup_object(filter)) return;
    u32 old=s->renderer;
    s->renderer=filter;
    if (filter) method(filter,F_ADDREF,0,0,0,0);
    if (old) method(old,F_RELEASE,0,0,0,0);
}

void w_movie_connect(WObject *source,u32 pin,const char *name)
{
    WMovie *s=&w_object(source->data,W_GRAPH)->movie;
    u32 size[2];
    if ((!pin && !s->renderer) || !measure(name,size)) return;
    u32 type=w_alloc(sizeof(u32)*18+88),format=type+72;
    u32 given=pin;
    if (!pin) pin=input_pin(s->renderer,type);
    if (!pin) return;
    u8 *m=w_ptr(type,72+88,1);
    memset(m,0,72+88);
    memcpy(m,&MEDIATYPE_Video,16); memcpy(m+16,&MEDIASUBTYPE_RGB24,16); memcpy(m+44,&FORMAT_VideoInfo,16);
    wr32(type+32,1);
    u32 bytes=((size[0]*3+3)&~3u)*size[1];
    wr32(type+40,bytes); wr32(type+64,88); wr32(type+68,format);
    for (u32 i=0;i<2;++i) { wr32(format+8+16*i,size[0]); wr32(format+12+16*i,size[1]); }
    wr32(format+40,333333);
    wr32(format+48,40); wr32(format+52,size[0]); wr32(format+56,size[1]);
    wr32(format+60,1|24<<16); wr32(format+68,bytes);
    u32 hr=method(pin,P_RECEIVE,source->va,type,0,2);
    if (!hr) method(pin,P_DISCONNECT,0,0,0,0);
    if (!given) method(pin,F_RELEASE,0,0,0,0);
    if (w_trace) fprintf(stderr,"WMV guest renderer %ux%u result=%08x\n",size[0],size[1],hr);
}
