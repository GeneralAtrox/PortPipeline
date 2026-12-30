/* Packed CPU copies last as long as their host resource. A GPU operation
   invalidates the resource through its view, never the binding itself. */
#include "bridge.h"

void dx_forget(Shadow *s)
{
    DROP(s->stage);free(s->data);memset(s,0,sizeof *s);
}

void dx_dirty(Machine *m,u64 a)
{
    if(!a) return;
    Obj *o=dx_find(m,a);
    if(o && o->kind>=SRV && o->kind<=DSV) o=dx_find(m,o->parent);
    if(!o || !resource(o->kind)) return;
    gpu(m)->shadow[o->slot].dirty=1;
    if(o->va==dx_state(m)->back) gpu(m)->back_matches=0;
}

void dx_outputs(Machine *m,int compute)
{
    Pipeline *p=&dx_state(m)->pipe;
    if(!compute){
        for(UINT j=0;j<p->nrt;j++) dx_dirty(m,p->rt[j]);
        dx_dirty(m,p->ds);
    }
    const u64 *uav=compute?p->cs:p->om;
    for(UINT j=0;j<UAVS;j++) if(uav[j]) dx_dirty(m,uav[j]);
}

static u64 offset(Obj *o,UINT sub)
{
    u64 bytes=0;
    for(UINT j=0;j<sub;j++){
        Shape t=dx_shape(o,j);
        bytes+=(u64)t.row*t.rows*t.depth;
    }
    return bytes;
}

static Shadow *allocate(Machine *m,Obj *o)
{
    Shadow *s=&gpu(m)->shadow[o->slot];
    if(!s->data){
        s->size=offset(o,dx_subs(o));
        if(!s->size || s->size>UINT32_MAX) return NULL;
        s->data=malloc(s->size);
    }
    return s->data?s:NULL;
}

void dx_seed(Machine *m,Obj *o,const D3D11_SUBRESOURCE_DATA *init)
{
    Shadow *s=&gpu(m)->shadow[o->slot];
    /* An unspecified initial value has no CPU copy. First use requires
       a GPU sample unless a complete upload supersedes it. */
    s->dirty=1;
    if(!init || !allocate(m,o)) return;
    u8 *p=s->data;
    UINT n=dx_subs(o);
    for(UINT i=0;i<n;i++){
        Shape t=dx_shape(o,i);
        D3D11_MAPPED_SUBRESOURCE src={(void *)init[i].pSysMem,init[i].SysMemPitch,init[i].SysMemSlicePitch};
        dx_rows(t,p,&src,0);
        p+=(u64)t.row*t.rows*t.depth;
    }
    s->dirty=0;s->packed=0;
}

void dx_upload(Machine *m,Obj *o,UINT sub,const D3D11_BOX *box,Shape t,
               const void *data,UINT pitch,UINT slice)
{
    Shadow *s=&gpu(m)->shadow[o->slot];
    if(o->va==dx_state(m)->back) gpu(m)->back_matches=0;
    if(s->dirty && (box || dx_subs(o)!=1)) return;
    if(!allocate(m,o)) return;
    Shape full=dx_shape(o,sub);
    u64 x=0,y=0,z=0;
    if(box){
        UINT width=box->right-box->left;
        /* For packed / block formats pixel offsets need not be byte
           offsets. Resample rather than assuming a linear texel size. */
        UINT f=o->kind==BUF?0:o->kind==TEX1?o->d.t1.Format:o->kind==TEX2?o->d.t2.Format:o->d.t3.Format;
        if(f==66 || (f>=68 && f<=84) || (f>=94 && f<=99)){s->dirty=1;return;}
        x=(u64)box->left*(t.row/width);y=box->top;z=box->front;
    }
    if(x+t.row>full.row || y+t.rows>full.rows || z+t.depth>full.depth){s->dirty=1;return;}
    u8 *dst=s->data+offset(o,sub);
    for(UINT k=0;k<t.depth;k++) for(UINT j=0;j<t.rows;j++)
        memcpy(dst+((k+z)*full.rows+j+y)*full.row+x,(const u8 *)data+(u64)k*slice+(u64)j*pitch,t.row);
    s->dirty=0;s->packed=0;
}

void dx_copy_shadow(Machine *m,u64 dst,u64 src)
{
    Obj *from=dx_find(m,src),*to=dx_find(m,dst);
    if(!from || !to || dst==src) return;
    Shadow *s=&gpu(m)->shadow[from->slot];
    dx_dirty(m,dst);
    if(!s->data || s->dirty) return;
    Shadow *d=allocate(m,to);
    if(d && s->size==d->size){memcpy(d->data,s->data,s->size);d->dirty=0;d->packed=0;}
}
