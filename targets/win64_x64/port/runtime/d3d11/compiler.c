/* Factorio resolves D3DCompile dynamically. No host file includes or guest
   callback pointers are passed to the compiler. Blobs expose guest bytes. */
#include "bridge.h"

static u32 blob(Machine *m,ID3DBlob *b,u64 out)
{
    if(!b) return 0;
    Obj *o=dx_new(m,BYTECODE);
    if(o){
        o->length=ID3D10Blob_GetBufferSize(b);
        o->bytes=w_copy(m,ID3D10Blob_GetBufferPointer(b),o->length);
    }
    DROP(b);
    if(!o) return OOM;
    if(!o->bytes){dx_drop(m,o->va);return OOM;}
    PUT(out,8,o->va);return 0;
}
u32 dx_compile(Machine *m)
{
    ID3DBlob *code=NULL,*errors=NULL;
    D3D_SHADER_MACRO defs[129]={0};
    if(!A(0) || !A(1) || !A(6) || !A(9)) return INVALID;
    PUT(A(9),8,0);
    if(A(10)) PUT(A(10),8,0);
    if(A(4) && A(4)!=1) return UNSUPPORTED;
    if(A(3)) for(UINT i=0;i<=128;i++){
        u64 p=A(3)+16*i,key=GET(p,8),val=GET(p+8,8);
        if(!key) break;
        if(i==128) return INVALID;
        defs[i].Name=STR(key);defs[i].Definition=val?STR(val):NULL;
    }
    HRESULT hr=D3DCompile(R(A(0),A(1)),A(1),A(2)?STR(A(2)):NULL,A(3)?defs:NULL,NULL,
        A(5)?STR(A(5)):NULL,STR(A(6)),U(7),U(8),&code,A(10)?&errors:NULL);
    u32 failure=blob(m,code,A(9));
    u32 err=blob(m,errors,A(10));
    return failure || err?OOM:HR(hr);
}
