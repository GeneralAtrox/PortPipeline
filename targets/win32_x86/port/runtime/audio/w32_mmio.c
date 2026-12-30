/* Bounded RIFF streams. Guest MMIOINFO pointers refer to guest storage,
 * never a host file or decoder. File bytes participate in normal rewind. */
#include "w32_history.h"
#include "w32_packs.h"

enum { RIFF=0x46464952, LIST=0x5453494c, NOT_FOUND=265, BAD=11 };
typedef struct { u32 id,data,size,pos,buffer,cap,base,end,owned,writable,file; } Stream;
static Stream streams[32];
static u32 serial;

void w_state_mmio(Snapshot *s) { SAVE(streams); SAVE(serial); }

static u32 open_stream(const u32 *a)
{
    u32 info=a[1],flags=a[2];
    if (info) wr32(info+12,257);
    if ((flags&3)==3) return 0;
    Stream *m=NULL;
    for (u32 i=0;i<32;++i) if (!streams[i].id) { m=streams+i; break; }
    if (!m) return 0;
    *m=(Stream){.writable=flags&3};
    if (info) { m->cap=rd32(info+20); m->buffer=rd32(info+24); }
    if (!a[0] && info && rd32(info+4)==0x204d454d) {
        if (!m->buffer || !m->cap || !w_span(m->buffer,m->cap,m->writable!=0)) return 0;
        m->data=m->buffer; m->size=(flags&0x1000) ? 0 : m->cap;
    } else if (m->writable && a[0] && (flags&0x1000)) {
        u32 open[]={a[0],0x1002};
        m->file=w_classic(A__lopen,open);
        if (m->file==UINT32_MAX) return 0;
        m->cap=65536;
        u32 alloc[]={64,m->cap};
        m->buffer=m->data=w_heap(A_GlobalAlloc,alloc);
        if (!m->data) { w_close(m->file); return 0; }
        m->owned=1;
    } else {
        if (!a[0] || m->writable) return 0;
        u32 args[]={a[0],0},file=w_classic(A__lopen,args);
        if (file==UINT32_MAX) return 0;
        u32 seek[]={file,0,2},n=w_classic(A__llseek,seek);
        seek[2]=0;
        if (n && n<=0x4000000 && !w_classic(A__llseek,seek)) {
            u32 alloc[]={0,n},data=w_heap(A_GlobalAlloc,alloc),io[]={file,data,n};
            if (data && w_classic(A__lread,io)==n) {
                m->data=data; m->size=n; m->owned=1;
            } else if (data) w_heap(A_GlobalFree,&data);
        }
        w_close(file);
        if (!m->data) return 0;
        if (!m->buffer || !m->cap) { m->buffer=m->data; m->cap=m->size; }
    }
    if (info) wr32(info+12,0);
    return m->id=0x75000000u+(++serial);
}

static u32 descend(Stream *m,const u32 *a)
{
    u32 out=a[1],parent=a[2],flags=a[3],p=m->pos,limit=m->size;
    if (!out) return BAD;
    if (parent) {
        u32 start=rd32(parent+12),size=rd32(parent+4);
        if (start>limit || size>limit-start || p<start) return NOT_FOUND;
        limit=start+size;
    }
    while (p<=limit && limit-p>=8) {
        u32 id=rd32(m->data+p),n=rd32(m->data+p+4),group=id==RIFF || id==LIST;
        p+=8;
        if (n>limit-p || (group && n<4)) return NOT_FOUND;
        u32 type=group ? rd32(m->data+p) : 0;
        if (!flags || ((flags&0x10) && id==rd32(out)) ||
            ((flags&0x60) && id==(u32)(flags&0x20 ? RIFF : LIST) && type==rd32(out+8))) {
            wr32(out,id); wr32(out+4,n); wr32(out+8,type); wr32(out+12,p); wr32(out+16,0);
            m->pos=p+4*group; return 0;
        }
        p+=n+(n&1);
    }
    return NOT_FOUND;
}

static u32 fill(Stream *m,u32 p)
{
    if (!p) return BAD;
    u32 n=m->size-m->pos;
    if (n>m->cap) n=m->cap;
    m->base=m->pos; m->end=m->pos+n;
    u32 buf=m->buffer==m->data ? m->data+m->pos : m->buffer;
    if (n && m->buffer!=m->data) memmove(w_ptr(buf,n,1),w_ptr(m->data+m->pos,n,0),n);
    memset(w_ptr(p,72,1),0,72);
    wr32(p+20,n); wr32(p+24,buf); wr32(p+28,buf); wr32(p+32,buf+n);
    wr32(p+36,buf+n); wr32(p+40,m->base); wr32(p+44,m->end); wr32(p+68,m->id);
    return 0;
}

static int reserve(Stream *m,u32 n)
{
    if (!m->writable || m->pos>0x4000000 || n>0x4000000-m->pos) return 0;
    u32 end=m->pos+n;
    if (end>m->cap) {
        if (!m->owned) return 0;
        u32 cap=m->cap;
        while (cap<end) cap*=2;
        u32 alloc[]={64,cap},data=w_heap(A_GlobalAlloc,alloc);
        if (!data) return 0;
        if (m->size) memcpy(w_ptr(data,m->size,1),w_ptr(m->data,m->size,0),m->size);
        w_heap(A_GlobalFree,&m->data);
        m->data=m->buffer=data; m->cap=cap;
    }
    if (end>m->size) m->size=end;
    return 1;
}

u32 w_mmio(WApi api,const u32 *a)
{
    if (api==A_mmioOpenA) return open_stream(a);
    Stream *m=NULL;
    for (u32 i=0;i<32;++i) if (a[0] && streams[i].id==a[0]) m=streams+i;
    if (!m) return api==A_mmioWrite || api==A_mmioRead || api==A_mmioSeek ? UINT32_MAX : 5;
    u32 p=a[1];
    switch (api) {
    case A_mmioWrite:
        if (!reserve(m,a[2])) return UINT32_MAX;
        if (a[2]) memmove(w_ptr(m->data+m->pos,a[2],1),w_ptr(p,a[2],0),a[2]);
        m->pos+=a[2]; return a[2];
    case A_mmioCreateChunk: {
        u32 type=a[2]&0x20 ? RIFF : a[2]&0x40 ? LIST : 0;
        if (!p || !reserve(m,type ? 12 : 8)) return 262;
        if (type) wr32(p,type);
        wr32(m->data+m->pos,rd32(p)); wr32(m->data+m->pos+4,rd32(p+4));
        m->pos+=8; wr32(p+12,m->pos); wr32(p+16,0x10000000);
        if (type) { wr32(m->data+m->pos,rd32(p+8)); m->pos+=4; }
        return 0;
    }
    case A_mmioClose: {
        u32 result=0;
        if (m->file) {
            u32 io[]={m->file,m->data,m->size,w_thread->cpu.esp-16,0};
            if (m->size && (!w_journal(A_WriteFile,io,w_file) || rd32(io[3])!=m->size)) result=262;
            w_close(m->file);
        }
        if (m->owned) w_heap(A_GlobalFree,&m->data);
        m->id=0; return result;
    }
    case A_mmioSeek: {
        s64 pos=(s32)p+(s64)(a[2]==2 ? m->size : a[2] ? m->pos : 0);
        if (a[2]>2 || pos<0 || pos>m->size) return UINT32_MAX;
        return m->pos=(u32)pos;
    }
    case A_mmioRead: {
        if ((s32)a[2]<0) return UINT32_MAX;
        u32 n=m->size-m->pos;
        if (n>a[2]) n=a[2];
        if (n) memmove(w_ptr(p,n,1),w_ptr(m->data+m->pos,n,0),n);
        m->pos+=n; return n;
    }
    case A_mmioDescend: return descend(m,a);
    case A_mmioAscend: {
        u32 start=rd32(p+12),n=rd32(p+4);
        if (m->writable && (rd32(p+16)&0x10000000)) {
            if (start<8 || start>m->pos) return BAD;
            n=m->pos-start;
            if ((n&1) && !reserve(m,1)) return 262;
            if (n&1) wr8(m->data+m->pos++,0);
            wr32(p+4,n); wr32(m->data+start-4,n); wr32(p+16,0);
            return 0;
        }
        if (start>m->size || n>m->size-start) return BAD;
        m->pos=start+n;
        if ((n&1) && m->pos<m->size) ++m->pos;
        return 0;
    }
    case A_mmioGetInfo: return fill(m,p);
    case A_mmioAdvance: m->pos=m->end; return fill(m,p);
    case A_mmioSetInfo: {
        u32 delta=rd32(p+28)-rd32(p+24);
        if (rd32(p+68)!=m->id || rd32(p+40)!=m->base || delta>m->end-m->base) return BAD;
        m->pos=m->base+delta; return 0;
    }
    default: return BAD;
    }
}
