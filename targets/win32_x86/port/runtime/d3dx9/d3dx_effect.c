/* D3DX9_25 effect and fragment interfaces. Host D3DXHANDLE values stay
 * in an object-local table. The only guest handles are indices or names. */
#include "d3d9/dx9.h"
#include "dxmath.h"
#include <d3dcompiler.h>

typedef uintptr_t Word;
typedef Word (*Call)(void *,Word,Word,Word,Word,Word,Word);
typedef struct {
    Call *vt;
} Native;
typedef struct {
    Native *self;
    Word *handles;
    u32 count;
    Device9 *saved;
    int begun,pass;
} Context;
static Context contexts[W_OBJECTS];

#define RUN(s,x,y,z) self->vt[s](self,(Word)(x),(Word)(y),(Word)(z),0,0,0)
#define HR(s,x,y,z) ((u32)RUN(s,x,y,z))
static u32 handle(Context *c,Word id)
{
    if (!id) return 0;
    for (u32 i=0;i<c->count;++i) if (c->handles[i]==id) return 0x6f000001+i;
    if (c->count==65535) return 0;
    Word *p=realloc(c->handles,sizeof(Word)*(c->count+1));
    if (!p) return 0;
    c->handles=p;
    p[c->count++]=id;
    return 0x6f000000+c->count;
}

static Word lookup(Context *c,u32 k)
{
    if (k-0x6f000001<c->count) return c->handles[k-0x6f000001];
    return k ? (Word)w_str(k) : 0;
}

static void restore(Context *c,int apply)
{
    Device9 *old=c->saved;
    if (!old) return;
    for (u32 i=0;i<18;++i) {
        u32 va=i<16 ? old->tex[i] : i==16 ? old->vs : old->ps;
        if (apply) n_set(i<16 ? &nine.tex[i] : i==16 ? &nine.vs : &nine.ps,va);
        if (va) w_release(n_obj(va));
    }
    if (apply) {
        nine.ff=old->ff;
        memcpy(nine.world,old->world,sizeof nine.world);
        memcpy(nine.transform,old->transform,sizeof nine.transform);
        memcpy(nine.sampler,old->sampler,sizeof nine.sampler);
        memcpy(nine.regs,old->regs,sizeof nine.regs);
    }
    free(old); c->saved=NULL;
}

void x_end(WObject *o)
{
    Context *c=contexts+(o-w_objects);
    Native *self=c->self;
    if (self) { RUN(2,0,0,0); ++w_fiber_epoch; }
    restore(c,0);
    free(c->handles); *c=(Context){0};
    if (o->type==X_CTAB && o->data) w_heap(A_GlobalFree,&o->data);
    if (o->flags) w_release(w_object(o->flags,X_POOL));
}

void x_cleanup(void)
{
    for (u32 i=0;i<W_OBJECTS;++i) if (contexts[i].self) x_end(w_objects+i);
}

#include "d3dx_fx_history.h"

static u32 publish(ID3DBlob *b,u32 out)
{
    if (!b) return 0;
    u32 hr=out ? x_buffer(out,(u32)b->lpVtbl->GetBufferSize(b),b->lpVtbl->GetBufferPointer(b)) : 0;
    b->lpVtbl->Release(b);
    return hr;
}

u32 x_effect(WApi api,const u32 *a)
{
    Native *self=NULL;
    WObject *pool=NULL;
    HRESULT hr;
    u32 type=api==A_D3DXCreateEffectPool ? X_POOL : api==A_D3DXCreateEffect ? X_EFFECT : X_LINK;
    u32 out=a[type==X_POOL ? 0 : type==X_LINK ? 2 : 7];
    if (!out || (type!=X_POOL && (!nine.device || a[0]!=nine.device))) return BAD;
    wr32(out,0);
    if (type==X_POOL) {
        HRESULT (*make)(Native **);
        if (!x_symbol("D3DXCreateEffectPool",&make)) return UNSUP;
        hr=make(&self);
    } else if (type==X_LINK) {
        HRESULT (*make)(void *,u32,Native **);
        if (!x_symbol("D3DXCreateFragmentLinker",&make)) return UNSUP;
        hr=make(x_device(),a[1],&self);
    } else {
        HRESULT (*make)(void *,const void *,u32,const D3D_SHADER_MACRO *,void *,u32,Native *,Native **,ID3DBlob **);
        if (!x_symbol("D3DXCreateEffect",&make) || a[4]) return UNSUP;
        if (!a[1] || !a[2]) return BAD;
        D3D_SHADER_MACRO macros[65]={0};
        for (u32 p=a[3],i=0;p && rd32(p);p+=8,++i) {
            if (i==64) return BAD;
            macros[i].Name=w_str(rd32(p)); macros[i].Definition=rd32(p+4) ? w_str(rd32(p+4)) : "";
        }
        if (a[6]) pool=w_object(a[6],X_POOL);
        ID3DBlob *errors=NULL;
        if (a[8]) wr32(a[8],0);
        hr=make(x_device(),w_ptr(a[1],a[2],0),a[2],macros,NULL,a[5],
                pool ? contexts[pool-w_objects].self : NULL,&self,&errors);
        if (FAILED(hr)) fprintf(stderr,"D3DXCreateEffect bytes=%u flags=%x result=%08lx %s\n",a[2],a[5],hr,
                                errors ? (const char *)errors->lpVtbl->GetBufferPointer(errors) : "");
        publish(errors,a[8]);
    }
    if (FAILED(hr)) return (u32)hr;
    WObject *o=w_create(type,out);
    contexts[o-w_objects].self=self; ++w_fiber_epoch;
    if (pool) { ++pool->refs; o->flags=pool->va; }
    return 0;
}

static u32 fragment(Context *c,u32 slot,const u32 *a)
{
    Native *self=c->self;
    u32 x=a[1],y=a[2],hr;
    ID3DBlob *code=NULL,*errors=NULL;
    switch (slot) {
    case 3: return n_get(nine.device,x);
    case 4: case 14: return HR(slot,0,0,0);
    case 5: case 6: return handle(c,RUN(slot,slot==5 ? x : (Word)w_str(x),0,0));
    case 7: {
        struct { const char *name; u32 version; } desc={0};
        hr=HR(7,lookup(c,x),&desc,0);
        if (!hr) { wr32(y,desc.name ? w_string(desc.name) : 0); wr32(y+4,desc.version); }
        return hr;
    }
    case 8: {
        u32 i=0;
        while (i<16384 && rd32(x+4*i)!=65535) ++i;
        if (i==16384) return BAD;
        u32 tokens[16385]={0};
        memcpy(tokens,w_ptr(x,4*(i+1),0),4*(i+1));
        return HR(8,tokens,0,0);
    }
    case 9: case 10:
        hr=slot==9 ? HR(9,&code,0,0) : HR(10,lookup(c,x),&code,0);
        if (!hr) return publish(code,slot==9 ? x : y);
        return hr;
    case 11: case 12: case 13: {
        if (a[4]>256 || !a[5]) return BAD;
        Word ids[256]={0};
        for (u32 i=0;i<a[4];++i) ids[i]=lookup(c,rd32(a[3]+4*i));
        hr=(u32)self->vt[11](self,(Word)w_str(x),y,(Word)ids,a[4],(Word)&code,(Word)&errors);
        publish(errors,a[6]);
        if (hr || !code) return hr;
        if (slot==11) return publish(code,a[5]);
        u32 out=w_thread->cpu.esp-16;
        hr=publish(code,out);
        if (hr) return hr;
        WObject *blob=w_object(rd32(out),X_BUFFER);
        hr=n_shader(slot==12 ? N_VS : N_PS,blob->data,a[5]);
        w_release(blob); return hr;
    }
    default: return UNSUP;
    }
}

static u32 describe(Native *self,u32 slot,Word h,u32 out)
{
    struct { const char *name,*semantic; u32 fields[10]; } desc={0};
    u32 hr=slot==3 ? HR(3,&desc,0,0) : HR(slot,h,&desc,0);
    if (hr) return hr;
    wr32(out,desc.name ? w_string(desc.name) : 0);
    if (slot==4) {
        wr32(out+4,desc.semantic ? w_string(desc.semantic) : 0);
        memcpy(w_ptr(out+8,36,1),desc.fields,36);
    } else {
        u32 n=slot==3 ? 12 : slot==5 ? 8 : 4;
        memcpy(w_ptr(out+4,n,1),(u8 *)&desc+8,n);
        if (slot==6) { wr32(out+8,0); wr32(out+12,0); }
    }
    return 0;
}

/* Compiler CTAB handles share the same PE32 indirection as effects.
 * Copy the SDK buffer so neither GetBufferPointer nor default values
 * can return an address in the host heap. */
u32 x_table(void *table,u32 out)
{
    Native *self=table;
    if (!out) { RUN(2,0,0,0); return 0; }
    u32 size=HR(4,0,0,0);
    u32 hr=n_allocate(X_CTAB,size,out);
    if (hr) { RUN(2,0,0,0); return hr; }
    WObject *o=w_object(rd32(out),X_CTAB);
    contexts[o-w_objects].self=self; ++w_fiber_epoch;
    memcpy(w_ptr(o->data,size,1),(void *)RUN(3,0,0,0),size);
    return 0;
}

static u32 constant(WObject *o,Context *c,u32 slot,const u32 *a)
{
    Native *self=c->self;
    u32 x=a[1],y=a[2],z=a[3];
    if (slot==3) return o->data;
    if (slot==4) return o->bytes;
    if (slot==5) {
        struct { const char *creator; u32 version,count; } desc={0};
        if (!x) return BAD;
        u32 hr=HR(5,&desc,0,0);
        if (!hr) {
            wr32(x,desc.creator ? w_string(desc.creator) : 0);
            wr32(x+4,desc.version); wr32(x+8,desc.count);
        }
        return hr;
    }
    if (slot==6) {
        struct { const char *name; u32 fields[10]; const void *value; } desc={0};
        if (!y || !z || !rd32(z)) return BAD;
        u32 count=1,hr=HR(6,lookup(c,x),&desc,&count);
        if (hr) return hr;
        wr32(y,desc.name ? w_string(desc.name) : 0);
        memcpy(w_ptr(y+4,40,1),desc.fields,40);
        Word offset=(Word)desc.value-RUN(3,0,0,0);
        wr32(y+44,offset<o->bytes ? o->data+(u32)offset : 0);
        wr32(z,count); return 0;
    }
    if (slot==7) return HR(7,lookup(c,x),0,0);
    if (slot<=10) return handle(c,RUN(slot,lookup(c,x),slot==9 ? (Word)w_str(y) : y,0));
    if (!x || x!=nine.device) return BAD;
    if (slot==11) return HR(11,x_device(),0,0);
    Word id=lookup(c,y);
    if (slot==13 || slot==15) return HR(slot,x_device(),id,z);
    if (slot==17) {
        HRESULT (*set)(Native *,void *,Word,float);
        float value;
        memcpy(&set,self->vt+slot,sizeof set);
        memcpy(&value,&z,4);
        return (u32)set(self,x_device(),id,value);
    }
    if (slot==23 || slot==26) return UNSUP;
    u32 bytes=slot==12 ? 1 : slot<=18 ? 4 : slot<=20 ? 16 : 64;
    u32 n=slot==19 || slot==21 || slot==24 ? 1 : a[4];
    if (!n || n>0xffffff/bytes || !w_span(z,n*bytes,0)) return BAD;
    return (u32)self->vt[slot](self,(Word)x_device(),id,(Word)w_ptr(z,n*bytes,0),n,0,0);
}

/* Arrays of matrix pointers are PE32 on the guest side. */
static u32 matrices(Native *self,u32 slot,Word id,u32 list,u32 n)
{
    void *rows[256];
    if (!n || n>256) return BAD;
    for (u32 i=0;i<n;++i) rows[i]=w_ptr(rd32(list+4*i),64,slot&1);
    return HR(slot,id,rows,n);
}

/* A clone owns its own parameter values and shares the pool. */
static u32 clone(WObject *o,Native *self,u32 device,u32 out)
{
    Native *copy=NULL;
    if (!out || !device || device!=nine.device) return BAD;
    wr32(out,0);
    u32 hr=HR(76,x_device(),&copy,0);
    if (hr) return hr;
    WObject *made=w_create(X_EFFECT,out);
    contexts[made-w_objects].self=copy; ++w_fiber_epoch;
    made->flags=o->flags;
    if (o->flags) ++w_object(o->flags,X_POOL)->refs;
    return 0;
}

u32 x_fx_method(WObject *o,u32 slot,const u32 *a)
{
    Context *c=contexts+(o-w_objects);
    Native *self=c->self;
    if (!slot) return w_query(o,a,0);
    if (!self) return BAD;
    if (o->type==X_CTAB) return constant(o,c,slot,a);
    if (o->type==X_LINK) return fragment(c,slot,a);
    u32 x=a[1],y=a[2],z=a[3];
    if (slot==3) return describe(self,slot,0,x);
    if (slot<=7) return describe(self,slot,lookup(c,x),y);
    if (slot<20) {
        if (slot==12 || slot==13 || slot==16 || slot==17)
            return handle(c,RUN(slot,slot&1 ? (Word)w_str(x) : x,0,0));
        Word key=slot==9 || slot==10 || slot==15 || slot==19 ? (Word)w_str(y) : y;
        return handle(c,RUN(slot,lookup(c,x),key,0));
    }
    if (slot<50) {
        Word id=lookup(c,x);
        if (slot==22 || slot==26) return HR(slot,id,y,0);
        if (slot==30) {
            float value;
            memcpy(&value,&y,4);
            HRESULT (*set)(Native *,Word,float);
            memcpy(&set,self->vt+slot,sizeof set);
            return (u32)set(self,id,value);
        }
        if (slot==42 || slot==43 || slot>=48) return matrices(self,slot,id,y,z);
        u32 size=slot<22 ? 1 : slot<34 ? 4 : slot<38 ? 16 : 64;
        u32 n=slot<22 || (slot>=44 ? slot>=46 : (slot-22)%4>=2) ? z : 1;
        if (!n || n>0xffffff/size) return BAD;
        return HR(slot,id,w_ptr(y,size*n,slot&1),n);
    }
    switch (slot) {
    case 50: return HR(50,lookup(c,x),w_str(y),0);
    case 51: {
        const char *str=NULL;
        u32 hr=HR(51,lookup(c,x),&str,0);
        if (!hr) wr32(y,str ? w_string(str) : 0);
        return hr;
    }
    case 52: {
        void *tex=x_texture(y);
        if (y && !tex) return BAD;
        u32 hr=HR(52,lookup(c,x),tex,0);
        x_texture_release(tex);
        return hr;
    }
    case 53: {
        if (!y) return BAD;
        void *tex=NULL;
        u32 hr=HR(53,lookup(c,x),&tex,0);
        if (hr) return hr;
        return n_get(x_texture_release(tex),y);
    }
    case 56: return HR(slot,lookup(c,x),y,z);
    case 57: if (o->flags) ++w_object(o->flags,X_POOL)->refs; wr32(x,o->flags); return 0;
    case 58: case 60: case 75: return HR(slot,lookup(c,x),0,0);
    case 59: case 74: return handle(c,RUN(slot,0,0,0));
    case 61: {
        Word h=0;
        u32 hr=HR(slot,lookup(c,x),&h,0);
        wr32(y,handle(c,h)); return hr;
    }
    case 62: return HR(slot,lookup(c,x),lookup(c,y),0);
    case 63: {
        if (c->begun || !x) return BAD;
        if (!(y&1)) {
            c->saved=malloc(sizeof nine);
            if (!c->saved) return OOM;
            *c->saved=nine;
            for (u32 i=0;i<18;++i) {
                u32 va=i<16 ? nine.tex[i] : i==16 ? nine.vs : nine.ps;
                if (va) ++n_obj(va)->refs;
            }
        }
        u32 hr=HR(slot,w_ptr(x,4,1),y|7,0);
        if (hr) restore(c,0); else c->begun=1;
        return hr;
    }
    case 64: {
        if (!c->begun || c->pass) return BAD;
        u32 hr=HR(slot,x,0,0);
        if (!hr) c->pass=1;
        return hr;
    }
    case 65: return c->pass ? HR(slot,0,0,0) : BAD;
    case 66: {
        if (!c->pass) return BAD;
        u32 hr=HR(slot,0,0,0);
        if (!hr) c->pass=0;
        return hr;
    }
    case 69: case 70: case 73: return HR(slot,0,0,0);
    case 76: return clone(o,self,x,y);
    case 67: {
        if (!c->begun || c->pass) return BAD;
        u32 hr=HR(slot,0,0,0);
        if (!hr) { restore(c,1); c->begun=0; }
        return hr;
    }
    case 68: return n_get(nine.device,x);
    default: return UNSUP;
    }
}
