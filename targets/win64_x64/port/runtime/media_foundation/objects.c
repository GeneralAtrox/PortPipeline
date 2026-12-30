/* Guest COM identities, owned references and bounded sample storage. */
#include "mf.h"

Object *mf_find(Machine *m,u64 a,u32 kind)
{
    if(!a) return NULL;
    Foundation *f=foundation(m);
    if(f) for(int j=0;j<256;j++) if(f->objects[j]==a){
        Object *o=(Object *)WRITE(a,sizeof *o);
        return o && o->self==a && o->refs && (!kind || o->kind==kind)?o:NULL;
    }
    return NULL;
}

Object *mf_new(Machine *m,u32 kind)
{
    Foundation *f=foundation(m);
    if(!f) return NULL;
    if(!f->vt){
        f->vt=w_alloc(m,48*8);
        if(!f->vt) return NULL;
        for(u32 j=0;j<48;j++) PUT(f->vt+8*j,8,MFPROC+8*j);
    }
    for(int j=0;j<256;j++) if(!f->objects[j]){
        u64 a=w_alloc(m,sizeof(Object));
        if(!a) break;
        Object *o=(Object *)M(a,sizeof *o);
        f->objects[j]=o->self=a;
        o->vt=f->vt;o->kind=kind;o->refs=1;
        if(kind==CLOCK) o->flags=2; /* MFCLOCK_STATE_STOPPED */
        if(kind==READER) o->flags=1;
        return o;
    }
    return NULL;
}

void mf_ref(Machine *m,u64 a,int add)
{
    if(!a) return;
    Object *o=mf_find(m,a,0);
    if(o){
        if(add) o->refs++;else mf_release(m,o);
    }else if(READ(a,8)){
        u64 vt=GET(a,8);
        if(READ(vt,24)){
            u64 fn=GET(vt+(add?8:16),8);
            if(guest_function(m,fn)) w_call(m,fn,a,0,0,0);
        }
    }
}
u32 mf_release(Machine *m,Object *o)
{
    if(!o) return 0;
    if(--o->refs) return o->refs;
    Foundation *f=foundation(m);
    for(int j=0;j<256;j++) if(f->objects[j]==o->self) f->objects[j]=0;
    mf_clear(m,o);
    for(u32 j=0;j<o->used;j++) mf_ref(m,o->children[j],0);
    mf_ref(m,o->object,0);mf_ref(m,o->callback,0);mf_ref(m,o->state,0);
    w_free(m,o->items);w_free(m,o->raw);w_free(m,o->self);
    return 0;
}
u32 mf_return(Machine *m,u64 out,u64 value)
{
    u32 hr=output(m,out,8,value);
    if(!hr) mf_ref(m,value,1);
    return hr;
}

Object *mf_buffer(Machine *m,u32 size,u32 mask)
{
    Object *o=mf_new(m,BUFFER);
    if(o){
        o->raw=w_alloc(m,(u64)size+mask);
        if(!o->raw){mf_release(m,o);return NULL;}
        o->data=(o->raw+mask)&~(u64)mask;o->size=size;
    }
    return o;
}
static u32 buffer_method(Machine *m,Object *o,u32 k)
{
    u64 b=A(1),c=A(2),d=A(3);
    if(k==3){
        if(!WRITE(b,8) || (c && !WRITE(c,4)) || (d && !WRITE(d,4))) return PTRERR;
        PUT(b,8,o->data);
        if(c) PUT(c,4,o->size);
        if(d) PUT(d,4,o->length);
        o->locked++;return 0;
    }
    if(k==4){if(!o->locked) return BADSTATE;o->locked--;return 0;}
    if(k==5 || k==7) return output(m,b,4,k==5?o->length:o->size);
    if(k!=6) return UNSUPPORTED;
    if(U(1)>o->size) return INVALID;
    o->length=U(1);return 0;
}

static void discard(Machine *m,Object *o,u32 index)
{
    u64 a=o->children[index];
    --o->used;
    memmove(o->children+index,o->children+index+1,8*(o->used-index));
    o->children[o->used]=0;mf_ref(m,a,0);
}
u32 mf_sample(Machine *m,Object *o,u32 k)
{
    if(o->kind==BUFFER) return buffer_method(m,o,k);
    u64 b=A(1);
    switch(k){
    case 33:return output(m,b,4,o->flags);
    case 34:o->flags=U(1);return 0;
    case 35:return o->valid&1?output(m,b,8,o->stamp):0xc00d36c8;
    case 36:o->valid|=1;o->stamp=b;return 0;
    case 37:return o->valid&2?output(m,b,8,o->duration):0xc00d36c9;
    case 38:o->valid|=2;o->duration=b;return 0;
    case 39:return output(m,b,4,o->used);
    case 40:return U(1)<o->used?mf_return(m,A(2),o->children[U(1)]):INVALID;
    case 42:
        if(!mf_find(m,b,BUFFER)) return INVALID;
        if(o->used==16) return NOMEM;
        o->children[o->used++]=b;mf_ref(m,b,1);return 0;
    case 43:
        if(U(1)>=o->used) return INVALID;
        discard(m,o,U(1));return 0;
    case 44:while(o->used) discard(m,o,0);return 0;
    case 41:case 45:case 46:break;
    default:return UNSUPPORTED;
    }
    u64 total=0;
    for(u32 j=0;j<o->used;j++) total+=mf_find(m,o->children[j],BUFFER)->length;
    if(total>UINT32_MAX) return INVALID;
    if(k==45) return output(m,b,4,total);
    if(k==41){
        if(!WRITE(b,8)) return PTRERR;
        if(!o->used) return BADSTATE;
        if(o->used==1) return mf_return(m,b,o->children[0]);
    }
    Object *dst=k==41?mf_buffer(m,(u32)total,0):mf_find(m,b,BUFFER);
    if(!dst) return k==41?NOMEM:INVALID;
    if(dst->size<total) return SMALLBUF;
    u32 pos=0;
    for(u32 j=0;j<o->used;j++){
        Object *src=mf_find(m,o->children[j],BUFFER);
        if(src->length) memmove(M(dst->data+pos,src->length),R(src->data,src->length),src->length);
        pos+=src->length;
    }
    dst->length=pos;
    if(k==46) return 0;
    while(o->used) discard(m,o,0);
    o->children[o->used++]=dst->self;
    return mf_return(m,b,dst->self);
}
