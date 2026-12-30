#include "dxc_guest.h"

const GUID compiler_class={0x73e22d93,0xe6ce,0x47f3,{0xb5,0xbf,0xf0,0x66,0x4f,0x39,0xc1,0xb0}};
const GUID compiler_id={0x228b4687,0x5a6a,0x4730,{0x90,0x0c,0x97,0x02,0xb2,0x20,0x3f,0x54}};
const GUID result_id={0x58346cda,0xdde7,0x4497,{0x94,0x61,0x6f,0x87,0xaf,0x5e,0x06,0x59}};
static const GUID utils_class={0x6245d6af,0x66e0,0x48fd,{0x80,0xb4,0x4d,0x27,0x17,0x96,0x74,0x8c}};
static const GUID utils_id={0x4605c4cb,0x2019,0x492a,{0xad,0xa4,0x65,0xf2,0x0b,0xb7,0xd6,0x7f}};
static const GUID operation_id={0xcedb484a,0xd4e9,0x445a,{0xb9,0x91,0xca,0x21,0xca,0x15,0x7d,0xc2}};
static const GUID encoding_id={0x7241d424,0x2646,0x4191,{0x97,0xc0,0x98,0xe9,0x6e,0x42,0xfc,0x68}};
static const GUID utf8_id={0x3da636c9,0xba71,0x4024,{0xa3,0x01,0x30,0xcb,0xf1,0x25,0x30,0x5b}};
enum {UTILS=1,COMPILER,RESULT,DXC_BLOB,UTF8};

static int supports(u32 kind,const GUID *id)
{
    if(!id) return 0;
    if(IsEqualGUID(id,&IID_IUnknown)) return 1;
    switch(kind){
    case UTILS:return IsEqualGUID(id,&utils_id);
    case COMPILER:return IsEqualGUID(id,&compiler_id);
    case RESULT:return IsEqualGUID(id,&result_id) || IsEqualGUID(id,&operation_id);
    case DXC_BLOB:case UTF8:return IsEqualGUID(id,&IID_ID3D10Blob) || IsEqualGUID(id,&encoding_id) ||
        (kind==UTF8 && IsEqualGUID(id,&utf8_id));
    default:return 0;
    }
}

static DxcGuest *record(Machine *m,u64 a)
{
    if(a<HEAP64 || a>m->d.brk-sizeof(DxcGuest)) return NULL;
    DxcGuest *g=OUT12(DxcGuest,a);
    return g->table==a+8 && g->refs && g->methods[0]==DXC_PROC?g:NULL;
}
static u64 make(Machine *m,u32 kind)
{
    u64 a=w_alloc(m,sizeof(DxcGuest));
    if(a){
        DxcGuest *g=OUT12(DxcGuest,a);
        g->table=a+8;g->kind=kind;g->refs=1;
        for(u32 i=0;i<16;i++) g->methods[i]=DXC_PROC+8*i;
    }
    return a;
}
static u32 release(Machine *m,u64 a)
{
    DxcGuest *g=record(m,a);
    if(!g || --g->refs==0){
        if(!g) return 0;
        if(g->owner==a) w_free(m,g->data);
        else if(g->owner) release(m,g->owner);
        for(u32 i=1;i<9;i++) if(g->outputs[i]) release(m,g->outputs[i]);
        w_free(m,a);return 0;
    }
    return g->refs;
}
static u32 query(Machine *m,u64 a,u64 iid,u64 out)
{
    if(!out) return ARG;
    PUT(out,8,0);
    DxcGuest *g=record(m,a);
    if(!g) return HR(E_FAIL);
    if(iid && !supports(g->kind,IN12(GUID,iid))) return NOFACE;
    g->refs++;PUT(out,8,a);return 0;
}
u32 dxc_create(Machine *m)
{
    if(!A(2)) return ARG;
    PUT(A(2),8,0);
    const GUID *cls=IN12(GUID,A(0));
    if(!cls || !A(1)) return ARG;
    u32 k=IsEqualGUID(cls,&utils_class)?UTILS:IsEqualGUID(cls,&compiler_class)?COMPILER:0;
    if(!k) return HR(CLASS_E_CLASSNOTAVAILABLE);
    if(!supports(k,IN12(GUID,A(1)))) return NOFACE;
    u64 a=make(m,k);PUT(A(2),8,a);return a?0:OOM;
}

/* The owner is self for copies, zero for caller-pinned bytes, or a retained
   parent for subranges. No allocation is shared with the host compiler. */
static u64 blob(Machine *m,const void *data,u64 size,u32 cp,int text)
{
    if(text && size && !((const u8 *)data)[size-1]) size--;
    u64 a=make(m,text?UTF8:DXC_BLOB);
    if(!a) return 0;
    DxcGuest *g=record(m,a);
    g->data=w_alloc(m,size+1);
    if(!g->data){release(m,a);return 0;}
    if(data && size) memcpy(M(g->data,size),data,size);
    g->size=size+(u32)text;g->encoding=cp;g->owner=a;
    return a;
}
static u64 as_utf8(Machine *m,DxcGuest *g)
{
    if(!g->size) return blob(m,NULL,0,CP_UTF8,1);
    const u8 *s=R(g->data,g->size);
    u64 n=g->size;
    if(n>=3 && !memcmp(s,"\xef\xbb\xbf",3)) return blob(m,s+3,n-3,CP_UTF8,1);
    int bom=n>=2 && s[0]==255 && s[1]==254;
    if(!bom && (g->encoding==CP_UTF8 || !g->encoding)) return blob(m,s,n,CP_UTF8,1);
    wchar_t *wide=NULL;
    if(bom || g->encoding==1200){
        if(n%2) return 0;
        n=n/2-(u32)bom;
        wide=malloc(2*n+2);
        if(wide) memcpy(wide,s+2*bom,2*n);
    }else{
        wide=malloc(2*n);
        if(wide) n=(u32)MultiByteToWideChar(g->encoding,0,(const char *)s,(int)n,wide,(int)n);
    }
    if(!wide) return 0;
    if(n && !wide[n-1]) n--;
    int bytes=WideCharToMultiByte(CP_UTF8,0,wide,(int)n,NULL,0,NULL,NULL);
    u64 a=blob(m,NULL,(u32)bytes,CP_UTF8,1);
    if(a && bytes) WideCharToMultiByte(CP_UTF8,0,wide,(int)n,(char *)M(record(m,a)->data,(u32)bytes),bytes,NULL,NULL);
    free(wide);return a;
}
static u32 load_file(Machine *m,u64 path,u64 cp,u64 out)
{
    wchar_t resolved[260];
    if(!path || !w_path(m,path,0,resolved)) return HR(E_ACCESSDENIED);
    FILE *f=_wfopen(resolved,L"rb");
    if(!f) return HR(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
    s64 size=_fseeki64(f,0,SEEK_END)?-1:_ftelli64(f);
    u64 a=0;
    if(size>=0 && size<=INT_MAX && !_fseeki64(f,0,SEEK_SET)){
        a=blob(m,NULL,(u64)size,cp?(u32)GET(cp,4):0,0);
        if(a && size && fread(M(record(m,a)->data,(u64)size),1,(size_t)size,f)!=(size_t)size){
            release(m,a);a=0;
        }
    }
    fclose(f);PUT(out,8,a);return a?0:HR(E_FAIL);
}
static u32 utils(Machine *m,u32 k)
{
    u64 src=A(1),a=0;
    if(k!=3 && k!=4 && k!=6 && k!=7 && k!=10) return UNSUPPORTED;
    u64 out=k==10?A(2):k==7?A(3):A(4);
    if(!out) return ARG;
    PUT(out,8,0);
    if(k==7) return load_file(m,src,A(2),out);
    u32 n=U(2);
    if(k==3 || k==10){
        DxcGuest *p=record(m,src);
        if(!p || p->kind<DXC_BLOB) return ARG;
        if(k==10) a=as_utf8(m,p);
        else{
            if(n>p->size || U(3)>p->size-n) return ARG;
            if((a=make(m,DXC_BLOB))!=0){
                DxcGuest *g=record(m,a);
                g->data=p->data+n;g->size=U(3);g->encoding=p->encoding;
                g->owner=src;p->refs++;
            }
        }
    }else{
        if((!src && n) || n>INT_MAX) return ARG;
        const void *bytes=n?R(src,n):NULL;
        if(k==6) a=blob(m,bytes,n,U(3),0);
        else if((a=make(m,DXC_BLOB))!=0){
            DxcGuest *g=record(m,a);
            g->data=src;g->size=n;g->encoding=U(3);
        }
    }
    PUT(out,8,a);return a?0:OOM;
}
u32 dxc_result(Machine *m,u64 out,u32 status,ID3D10Blob **parts)
{
    u64 a=make(m,RESULT);
    if(!a) return OOM;
    DxcGuest *g=record(m,a);
    g->status=status;
    for(u32 i=1;i<9;i++){
        ID3D10Blob *part=parts[i];
        if(!part && i!=2) continue;
        const void *p=part?ID3D10Blob_GetBufferPointer(part):NULL;
        u64 n=part?ID3D10Blob_GetBufferSize(part):0;
        g->outputs[i]=blob(m,p,n,i==2?CP_UTF8:0,i==2);
        if(!g->outputs[i]){release(m,a);return OOM;}
    }
    PUT(out,8,a);return 0;
}
u64 dxc_dispatch(Machine *m)
{
    u32 k=(u32)((m->cpu.rip-DXC_PROC)/8);
    u64 a=A(0),b=A(1),c=A(2);
    DxcGuest *g=record(m,a);
    if(!g) return ARG;
    if(!k) return b?query(m,a,b,c):ARG;
    if(k==1) return ++g->refs;
    if(k==2) return release(m,a);
    if(g->kind==UTILS) return utils(m,k);
    if(g->kind==COMPILER && k==3){
        u64 out=A(6);
        if(!out) return ARG;
        PUT(out,8,0);
        if(!supports(RESULT,IN12(GUID,A(5)))) return NOFACE;
        return dxc_compile(m,out);
    }
    if(g->kind==RESULT){
        u64 output=U(1)<9?g->outputs[U(1)]:0;
        switch(k){
        case 3:if(!b) return ARG;PUT(b,4,g->status);return 0;
        case 4:return query(m,g->outputs[1],0,b);
        case 5:return query(m,g->outputs[2],0,b);
        case 6:return output!=0;
        case 7:
            if(A(4)) PUT(A(4),8,0);
            if(!c) return ARG;
            return query(m,output,c,A(3));
        case 8:case 9:{
            u32 count=0;
            for(u32 i=1;i<9;i++) if(g->outputs[i]){
                if(k==9 && count==U(1)) return i;
                count++;
            }
            return k==8?count:0;
        }
        case 10:return 1;
        }
    }
    if(g->kind>=DXC_BLOB){
        if(k==3) return g->data;
        if(k==4) return g->size;
        if(k==5){
            if(!b || !c) return ARG;
            PUT(b,4,g->encoding!=0);PUT(c,4,g->encoding);return 0;
        }
        if(k==6 && g->kind==UTF8) return g->data;
        if(k==7 && g->kind==UTF8) return g->size-1;
    }
    return UNSUPPORTED;
}
