/* ID3DXSprite and ID3DXFont. A sprite batch draws at End or Flush, on top of
 * whatever the game painted since Begin. GDI renders each string once.
 * Nearest existing: d3dx_objects.c, which had one draw and one GDI pass per
 * call and is near its size limit with the meshes. */
#include "d3d9/dx9.h"
#include "dxmath.h"

typedef struct { float p[4]; u32 color; float uv[2]; } QuadVertex;
typedef struct { u32 texture; QuadVertex v[4]; } Quad;
typedef struct { float matrix[16]; u32 count,capacity,list; } Batch;
typedef struct { u32 key[2],texture,result,used; s32 area[4]; } String;
typedef char string_size[sizeof(String)==36 && sizeof(Batch)==X_SPRITE_BYTES ? 1 : -1];

static u32 submit(const Quad *q,u32 n)
{
    static const u8 corner[6]={0,1,2,2,1,3};
    if (!nine.scene) return BAD;
    u32 alloc[]={0,n*6*sizeof(QuadVertex)},p=w_heap(A_GlobalAlloc,alloc);
    if (!p) return OOM;
    QuadVertex *v=(QuadVertex *)w_ptr(p,alloc[1],1);
    for (u32 i=0;i<n*6;++i) v[i]=q[i/6].v[corner[i%6]];
    Device9 saved=nine;
    nine.vs=nine.ps=nine.decl=nine.streams[0].vb=nine.ib=0;
    nine.fvf=0x144;
    memset(nine.tex,0,sizeof nine.tex);
    n_defaults(saved.ff.vp[2],saved.ff.vp[3]);
    memcpy(nine.ff.vp,saved.ff.vp,16);
    nine.ff.rs[7]=nine.ff.rs[14]=0; nine.ff.rs[27]=1;
    nine.ff.rs[19]=5; nine.ff.rs[20]=6; nine.ff.rs[22]=1;
    nine.ff.stage[0][4]=4;
    u32 hr=0;
    for (u32 i=0;i<n && !hr;) {
        u32 first=i++;
        while (i<n && q[i].texture==q[first].texture) ++i;
        nine.tex[0]=q[first].texture;
        u32 args[]={nine.device,4,2*(i-first),p+first*6*(u32)sizeof(QuadVertex),sizeof(QuadVertex)};
        hr=n_draw(83,args);
    }
    nine=saved;
    w_heap(A_GlobalFree,&p);
    return hr;
}

static Batch *batch(WObject *o) { return (Batch *)w_ptr(o->data,sizeof(Batch),1); }

/* The queue holds one reference to each texture. */
static u32 flush(WObject *o,int draw)
{
    Batch *b=batch(o);
    u32 n=b->count,hr=0;
    if (!n) return 0;
    Quad *q=(Quad *)w_ptr(b->list,n*sizeof *q,0);
    if (draw) hr=submit(q,n);
    for (u32 i=0;i<n;++i) w_release(n_obj(q[i].texture));
    batch(o)->count=0;
    return hr;
}

static u32 queue(WObject *o,const Quad *q)
{
    Batch *b=batch(o);
    if (b->count==b->capacity) {
        u32 capacity=b->capacity ? 2*b->capacity : 64,alloc[]={0,capacity*sizeof *q};
        u32 list=w_heap(A_GlobalAlloc,alloc);
        if (!list) return OOM;
        b=batch(o);
        if (b->count) memcpy(w_ptr(list,b->count*sizeof *q,1),w_ptr(b->list,b->count*sizeof *q,0),b->count*sizeof *q);
        if (b->list) w_heap(A_GlobalFree,&b->list);
        b->list=list; b->capacity=capacity;
    }
    memcpy(w_ptr(b->list+b->count++*(u32)sizeof *q,sizeof *q,1),q,sizeof *q);
    ++n_obj(q->texture)->refs;
    return 0;
}

static u32 quad(WObject *sprite,WObject *texture,const u32 rect[4],const float center[3],const float pos[3],u32 color)
{
    Image9 s=texture->d3d9;
    Quad out={.texture=texture->va};
    for (u32 i=0;i<4;++i) {
        QuadVertex *v=out.v+i;
        float u=(float)rect[(i&1)*2],t=(float)rect[1+(i&2)];
        v->uv[0]=u/(float)s.w; v->uv[1]=t/(float)s.h;
        float q[]={pos[0]-center[0]+u-(float)rect[0],pos[1]-center[1]+t-(float)rect[1],pos[2]-center[2],1};
        if (sprite) {
            const float *m=batch(sprite)->matrix;
            for (int j=0;j<4;++j) for (int k=0;k<4;++k) v->p[j]+=q[k]*m[k*4+j];
            if (v->p[3]) {
                v->p[3]=1/v->p[3];
                for (int j=0;j<3;++j) v->p[j]*=v->p[3];
            }
        } else memcpy(v->p,q,16);
        v->p[0]-=.5f; v->p[1]-=.5f; v->color=color;
    }
    return sprite && sprite->locked ? queue(sprite,&out) : submit(&out,1);
}

u32 x_sprite(WObject *o,u32 slot,const u32 *a)
{
    switch (slot) {
    case 4: memcpy(w_ptr(a[1],64,1),batch(o)->matrix,64); return 0;
    case 5: memcpy(batch(o)->matrix,w_ptr(a[1],64,0),64); return 0;
    case 8: if (o->locked) return BAD; o->locked=1; o->flags=a[1]; return 0;
    case 9: {
        if (!o->locked) return BAD;
        WObject *tex=w_object(a[1],N_TEX);
        u32 r[]={0,0,tex->d3d9.w,tex->d3d9.h};
        float c[3]={0},p[3]={0};
        if (a[2]) memcpy(r,w_ptr(a[2],16,0),16);
        if (a[3]) memcpy(c,w_ptr(a[3],12,0),12);
        if (a[4]) memcpy(p,w_ptr(a[4],12,0),12);
        return quad(o,tex,r,c,p,a[5]);
    }
    case 10: return o->locked ? flush(o,1) : BAD;
    case 11: if (!o->locked) return BAD; o->locked=0; return flush(o,1);
    case 12: case 13: return 0;
    default: return UNSUP;
    }
}

static String *strings(WObject *o) { return (String *)w_ptr(o->data+64,X_STRINGS*sizeof(String),1); }

void x_text_drop(WObject *o)
{
    if (o->type==X_SPRITE) {
        flush(o,0);
        if (batch(o)->list) w_heap(A_GlobalFree,&batch(o)->list);
    } else if (o->type==X_FONT) {
        for (u32 i=0;i<X_STRINGS;++i) {
            u32 texture=strings(o)[i].texture;
            if (texture) w_release(n_obj(texture));
        }
    }
}

static int text(HDC dc,const void *str,u32 len,u32 step,RECT *r,u32 flags)
{
    return step==1 ? DrawTextA(dc,str,(int)len,r,flags) : DrawTextW(dc,str,(int)len,r,flags);
}

/* The box around aligned text, which may leave its rectangle: that is often
 * just a point. DT_CALCRECT returns this box. GDI would keep the top edge, so
 * text centred on a point would measure half its height. */
static RECT box(HDC dc,const void *str,u32 len,u32 step,RECT r,u32 flags)
{
    RECT b=r;
    text(dc,str,len,step,&b,(flags&~(u32)(DT_CENTER|DT_RIGHT|DT_VCENTER|DT_BOTTOM))|DT_CALCRECT);
    LONG w=b.right-b.left,h=b.bottom-b.top,x=r.left,y=r.top;
    if (flags&DT_RIGHT) x=r.right-w; else if (flags&DT_CENTER) x=(r.left+r.right-w)/2;
    if (flags&DT_SINGLELINE) {
        if (flags&DT_BOTTOM) y=r.bottom-h; else if (flags&DT_VCENTER) y=(r.top+r.bottom-h)/2;
    }
    return (RECT){x,y,x+w,y+h};
}

/* Measure or draw with the rectangle's corner at the origin. */
static void render(WObject *o,String *out,const void *str,u32 len,u32 step,RECT rect,u32 flags)
{
    u32 p=o->data;
    HDC dc=CreateCompatibleDC(NULL);
    HFONT f=CreateFontA((int)rd32(p),(int)rd32(p+4),0,0,(int)rd32(p+8),rd32(p+16),0,0,
                        rd8(p+20),rd8(p+21),0,rd8(p+22),rd8(p+23),w_str(p+24));
    if (!dc || !f) w_fail("font resources",p);
    HGDIOBJ old=SelectObject(dc,f);
    RECT span=rect;
    if (flags&DT_CALCRECT) out->result=(u32)text(dc,str,len,step,&span,flags);
    if (flags&(DT_CALCRECT|DT_NOCLIP)) span=box(dc,str,len,step,rect,flags);
    if (!(flags&DT_CALCRECT) && flags&DT_NOCLIP) {
        /* Italic and wide glyphs overhang by part of the height. */
        TEXTMETRICA m={0};
        GetTextMetricsA(dc,&m);
        InflateRect(&span,m.tmHeight/2,1);
    }
    LONG width=span.right-span.left,height=span.bottom-span.top;
    out->area[0]=span.left; out->area[1]=span.top; out->area[2]=span.right; out->area[3]=span.bottom;
    if (!(flags&DT_CALCRECT) && width>0 && height>0 && width<=4096 && height<=4096) {
        BITMAPINFO info={0};
        info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth=width; info.bmiHeader.biHeight=-height;
        info.bmiHeader.biPlanes=1; info.bmiHeader.biBitCount=32;
        void *bits=NULL;
        HBITMAP image=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,NULL,0);
        if (!image) w_fail("font image",(u32)width);
        HGDIOBJ prior=SelectObject(dc,image);
        SetBkMode(dc,TRANSPARENT); SetTextColor(dc,0xffffff);
        memset(bits,0,(size_t)width*height*4);
        OffsetRect(&rect,-span.left,-span.top);
        out->result=(u32)text(dc,str,len,step,&rect,flags);
        GdiFlush();
        u32 slot=w_thread->cpu.esp-16;
        if (!n_image(N_TEX,(u32)width,(u32)height,1,1,0,21,1,slot)) {
            WObject *texture=n_obj(rd32(slot));
            u32 *dst=(u32 *)w_ptr(texture->data,texture->bytes,1);
            for (int i=0;i<width*height;++i) dst[i]=(((u32 *)bits)[i]<<24)|0xffffff;
            out->texture=texture->va;
        } else out->result=0;
        SelectObject(dc,prior); DeleteObject(image);
    }
    SelectObject(dc,old); DeleteObject(f); DeleteDC(dc);
}

/* The least recently used string gives way. The clock is in the font. */
static String *find(WObject *o,const u32 key[2])
{
    String *s=strings(o),*oldest=s;
    ++o->flags;
    for (u32 i=0;i<X_STRINGS;++i) {
        if (s[i].used && s[i].key[0]==key[0] && s[i].key[1]==key[1]) { s[i].used=o->flags; return s+i; }
        if (s[i].used<oldest->used) oldest=s+i;
    }
    if (oldest->texture) w_release(n_obj(oldest->texture));
    *oldest=(String){.key={key[0],key[1]}};
    return oldest;
}

static u64 digest(u64 h,const void *data,u32 n)
{
    for (const u8 *p=data;n--;++p) h=(h^*p)*0x100000001b3ull;
    return h;
}

u32 x_font(WObject *o,u32 slot,const u32 *a)
{
    if (slot==16 || slot==17) return 0;
    if (slot==4) { memcpy(w_ptr(a[1],56,1),w_ptr(o->data,56,0),56); return 0; }
    if (slot!=14 && slot!=15) return UNSUP;
    u32 flags=a[5],len=a[3],step=slot==14 ? 1 : 2;
    if (!a[2] || !a[4] || flags&DT_MODIFYSTRING) return 0;
    RECT rect;
    memcpy(&rect,w_ptr(a[4],16,0),16);
    if (!(flags&(DT_CALCRECT|DT_NOCLIP)) && (rect.right<=rect.left || rect.bottom<=rect.top)) return 0;
    if (len==UINT32_MAX) {
        len=0;
        while (len<65536 && (step==1 ? rd8(a[2]+len) : rd16(a[2]+len*2))) ++len;
    }
    if (!len || len>65536) return 0;
    const void *str=w_ptr(a[2],len*step,0);
    RECT local={0,0,rect.right-rect.left,rect.bottom-rect.top};
    u32 shape[]={flags,step,(u32)local.right,(u32)local.bottom};
    u64 h=digest(digest(0xcbf29ce484222325ull,shape,sizeof shape),str,len*step);
    u32 key[]={(u32)h,(u32)(h>>32)};
    String *s=find(o,key);
    if (!s->used) {
        String made=*s;
        render(o,&made,str,len,step,local,flags);
        made.used=o->flags; *s=made;
    }
    if (flags&DT_CALCRECT) {
        LONG out[]={rect.left+s->area[0],rect.top+s->area[1],rect.left+s->area[2],rect.top+s->area[3]};
        memcpy(w_ptr(a[4],16,1),out,16);
        return s->result;
    }
    if (!s->texture) return 0;
    WObject *texture=n_obj(s->texture);
    u32 area[]={0,0,texture->d3d9.w,texture->d3d9.h};
    float pos[]={(float)(rect.left+s->area[0]),(float)(rect.top+s->area[1]),0},center[3]={0};
    return quad(a[1] ? w_object(a[1],X_SPRITE) : NULL,texture,area,center,pos,a[6]) ? 0 : s->result;
}
