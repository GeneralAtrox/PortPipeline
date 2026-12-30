/* Copy pitched data row by row. Mapped host addresses never enter guest RAM. */
#include "bridge.h"

static UINT mip(UINT v,UINT level){return max(1u,v>>level);}
static UINT mips(Obj *o)
{
    return o->kind==TEX1?o->d.t1.MipLevels:o->kind==TEX2?o->d.t2.MipLevels:
           o->kind==TEX3?o->d.t3.MipLevels:1;
}
UINT dx_subs(Obj *o)
{
    UINT w=o->d.t1.Width;
    if(o->kind==BUF) return 1;
    if(o->kind>=TEX2) w=max(w,o->d.t2.Height);
    if(o->kind==TEX3) w=max(w,o->d.t3.Depth);
    if(!w || w>16384) return 0;
    if(!mips(o)){
        UINT n=1;
        while(w>>=1) n++;
        if(o->kind==TEX1) o->d.t1.MipLevels=n;
        if(o->kind==TEX2) o->d.t2.MipLevels=n;
        if(o->kind==TEX3) o->d.t3.MipLevels=n;
    }
    UINT count=o->kind==TEX1?o->d.t1.ArraySize:o->kind==TEX2?o->d.t2.ArraySize:1;
    return mips(o)<=15 && count<=2048?mips(o)*count:0;
}
static Shape shape(UINT f,UINT w,UINT h,UINT d)
{
    Shape t={0,h,d};
    if((f>=70 && f<=84) || (f>=94 && f<=99)){
        t.row=((w+3)/4)*((f<=72 || (f>=79 && f<=81))?8:16);
        t.rows=(h+3)/4;
    }else if(f==68 || f==69) t.row=((w+1)/2)*4;
    else if(f==66) t.row=(w+7)/8;
    else if(f && (f<=93 || f==115)){
        UINT bytes=f<=4?16:f<=8?12:f<=22?8:f<=47?4:f<=59?2:f<=65?1:
                   f==85 || f==86 || f==115?2:4;
        t.row=w*bytes;
    }
    return t;
}
Shape dx_shape(Obj *o,UINT i)
{
    Desc *d=&o->d;
    UINT n=i%mips(o);
    if(o->kind==BUF){Shape b={d->buf.ByteWidth,1,1};return b;}
    if(o->kind==TEX1) return shape(d->t1.Format,mip(d->t1.Width,n),1,1);
    if(o->kind==TEX2) return shape(d->t2.Format,mip(d->t2.Width,n),mip(d->t2.Height,n),1);
    return shape(d->t3.Format,mip(d->t3.Width,n),mip(d->t3.Height,n),mip(d->t3.Depth,n));
}
void dx_rows(Shape t,u8 *bytes,D3D11_MAPPED_SUBRESOURCE *map,int upload)
{
    for(UINT z=0;z<t.depth;z++) for(UINT y=0;y<t.rows;y++){
        u8 *p=(u8 *)map->pData+(u64)z*map->DepthPitch+(u64)y*map->RowPitch;
        if(upload) memcpy(p,bytes,t.row);else memcpy(bytes,p,t.row);
        bytes+=t.row;
    }
}

u32 dx_map(Machine *m,UINT k)
{
    State *s=dx_state(m);
    u64 a=A(1);
    UINT i=U(2);
    ID3D11Resource *res=HOST(a,0);
    Obj *o=dx_find(m,a);
    if(!res || !o || !resource(o->kind) || i>=dx_subs(o)) return INVALID;
    Mapping *used=NULL,*empty=NULL;
    for(UINT j=0;j<64;j++){
        Mapping *v=s->maps+j;
        if(v->resource==a && v->sub==i) used=v;
        if(!v->resource) empty=v;
    }
    Shape t=dx_shape(o,i);
    u64 size=(u64)t.row*t.rows*t.depth;
    if(!size || size>CAP64) return INVALID;
    D3D11_MAPPED_SUBRESOURCE host;
    if(k==15){
        if(!used) return INVALID;
        HRESULT hr=S_OK;
        if(used->type!=D3D11_MAP_READ){
            hr=ID3D11DeviceContext_Map(DC,res,i,(D3D11_MAP)used->type,0,&host);
            if(SUCCEEDED(hr)){
                dx_rows(t,R(used->shadow,size),&host,1);
                ID3D11DeviceContext_Unmap(DC,res,i);
                dx_upload(m,o,i,NULL,t,R(used->shadow,size),t.row,t.row*t.rows);
            }
        }
        if(used->shadow!=o->bytes) w_free(m,used->shadow);
        memset(used,0,sizeof *used);dx_drop(m,a);
        return HR(hr);
    }
    UINT type=U(3); /* DO_NOT_WAIT waits: see result() in context.c. */
    u64 out=A(5);
    if(!empty || used || !out || type<1 || type>5) return INVALID;
    int dynamic=o->kind==BUF && o->d.buf.Usage==D3D11_USAGE_DYNAMIC;
    if(dynamic && !o->bytes) o->bytes=w_alloc(m,size);
    u64 shadow=dynamic?o->bytes:w_alloc(m,size);
    if(!shadow) return OOM;
    /* Ordinary dynamic writes touch only the arena until Unmap. */
    int deferred=dynamic && (type==D3D11_MAP_WRITE_DISCARD ||
        (type==D3D11_MAP_WRITE_NO_OVERWRITE &&
         (o->d.buf.BindFlags&(D3D11_BIND_VERTEX_BUFFER|D3D11_BIND_INDEX_BUFFER))));
    HRESULT hr=deferred?S_OK:ID3D11DeviceContext_Map(DC,res,i,(D3D11_MAP)type,0,&host);
    if(FAILED(hr)){if(!dynamic) w_free(m,shadow);return HR(hr);}
    if(type==D3D11_MAP_READ || type==D3D11_MAP_READ_WRITE){
        dx_rows(t,M(shadow,size),&host,0);
        dx_upload(m,o,i,NULL,t,R(shadow,size),t.row,t.row*t.rows);
    }
    else if(type==D3D11_MAP_WRITE_DISCARD) memset(M(shadow,size),0,(size_t)size);
    if(!deferred) ID3D11DeviceContext_Unmap(DC,res,i);
    o->refs++;
    empty->resource=a;empty->shadow=shadow;empty->type=type;empty->sub=i;
    PUT(out,8,shadow);PUT(out+8,4,t.row);PUT(out+12,4,t.row*t.rows);
    return 0;
}

static int fits(Obj *o,UINT i,const D3D11_BOX *box,UINT x,UINT y,UINT z)
{
    if(!o || !resource(o->kind) || i>=dx_subs(o)) return 0;
    UINT level=i%mips(o);
    UINT width=mip(o->d.t1.Width,level);
    UINT height=o->kind>=TEX2?mip(o->d.t2.Height,level):1;
    UINT depth=o->kind==TEX3?mip(o->d.t3.Depth,level):1;
    return x<=width && y<=height && z<=depth && (!box ||
        (box->right<=width-x && box->bottom<=height-y && box->back<=depth-z));
}
static u32 update(Machine *m,Obj *o,ID3D11Resource *res,UINT k)
{
    UINT i=U(2),row=U(5),slice=U(6);
    const D3D11_BOX *box=DX_IN(D3D11_BOX,A(3));
    if(!A(4) || !fits(o,i,box,0,0,0)) return INVALID;
    Shape t=dx_shape(o,i);
    if(box){
        if(box->left>=box->right || box->top>=box->bottom || box->front>=box->back) return 0;
        UINT w=box->right-box->left;
        if(o->kind==BUF) t.row=w;
        else{
            UINT f=o->kind==TEX1?o->d.t1.Format:o->kind==TEX2?o->d.t2.Format:o->d.t3.Format;
            t=shape(f,w,box->bottom-box->top,box->back-box->front);
        }
    }
    if(!t.row || (t.rows>1 && row<t.row)) return INVALID;
    u64 size=t.row+(t.rows-1ull)*row;
    void *p=R(A(4),size+(t.depth-1ull)*slice);
    if(k==116) ID3D11DeviceContext1_UpdateSubresource1(gpu(m)->ctx,res,i,box,p,row,slice,U(7));
    else ID3D11DeviceContext_UpdateSubresource(DC,res,i,box,p,row,slice);
    if(k==116 && (U(7)&D3D11_COPY_DISCARD)) dx_dirty(m,o->va);
    dx_upload(m,o,i,box,t,p,row,slice);
    return 0;
}

u32 dx_transfer(Machine *m,UINT k)
{
    ID3D11Resource *dst=HOST(A(1),0),*src;
    if(!dst) return INVALID;
    switch(k){
    case 46:case 115:
        src=HOST(A(6),0);
        if(!src || !fits(dx_find(m,A(6)),U(7),DX_IN(D3D11_BOX,A(8)),0,0,0) ||
           !fits(dx_find(m,A(1)),U(2),NULL,U(3),U(4),U(5))) return INVALID;
        if(k==115) ID3D11DeviceContext1_CopySubresourceRegion1(gpu(m)->ctx,dst,U(2),U(3),U(4),U(5),
            src,U(7),DX_IN(D3D11_BOX,A(8)),U(9));
        else ID3D11DeviceContext_CopySubresourceRegion(DC,dst,U(2),U(3),U(4),U(5),src,U(7),DX_IN(D3D11_BOX,A(8)));
        break;
    case 47:
        src=HOST(A(2),0);
        if(!src) return INVALID;
        ID3D11DeviceContext_CopyResource(DC,dst,src);
        dx_copy_shadow(m,A(1),A(2));return 0;
    case 48:case 116:return update(m,dx_find(m,A(1)),dst,k);
    case 57:
        src=HOST(A(3),0);
        if(!src) return INVALID;
        ID3D11DeviceContext_ResolveSubresource(DC,dst,U(2),src,U(4),(DXGI_FORMAT)U(5));break;
    case 117:ID3D11DeviceContext1_DiscardResource(gpu(m)->ctx,dst);break;
    default:return UNSUPPORTED;
    }
    dx_dirty(m,A(1));
    return 0;
}
