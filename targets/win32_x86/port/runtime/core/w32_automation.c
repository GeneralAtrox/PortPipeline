/* PE32 SAFEARRAYs. Guest pointers only, including the hidden VARTYPE.
 * Support scalar elements and owned BSTRs, not IUnknown or record types. */
#include "w32.h"

#define BAD 0x80070057u
#define OOM 0x8007000eu
#define LOCKED 0x8002000du
#define INDEX 0x8002000bu
#define LIMIT (64u<<20)

static u32 width(u32 type)
{
    switch (type) {
    case 16: case 17: return 1;
    case 2: case 11: case 18: return 2;
    case 3: case 4: case 8: case 10: case 19: case 22: case 23: return 4;
    case 5: case 6: case 7: case 20: case 21: return 8;
    default: return 0;
    }
}

static u32 reserve(u32 size)
{
    return w_heap(A_GlobalAlloc,(u32[]){64,size ? size : 1});
}

static void drop(u32 p)
{
    if (p) w_heap(A_GlobalFree,&p);
}

static void release_strings(u32 start,u32 end)
{
    for (u32 p=start;p<end;p+=4) {
        u32 str=rd32(p);
        if (str) drop(str-4);
    }
}

static u32 copy_string(u32 out,u32 value)
{
    u32 clone=0;
    if (value) {
        u32 args[]={value,rd32(value-4),0};
        clone=w_extended(A_SysAllocStringByteLen,args);
        if (!clone) return OOM;
    }
    wr32(out,clone); return 0;
}

static u32 byte_count(u32 p,u32 count)
{
    u32 bytes=rd32(p+4);
    for (u32 i=0;i<rd16(p);++i) {
        u32 n=i ? rd32(p+16+8*i) : count;
        if (n && bytes>LIMIT/n) return UINT32_MAX;
        bytes*=n;
    }
    return bytes;
}

static u32 create(u32 type,u32 dims,u32 bounds,int vector,u32 lower)
{
    u32 size=width(type);
    if (!size || !dims || dims>16 || (!vector && !bounds)) return 0;
    u32 base=reserve(20+8*dims);
    if (!base) return 0;
    u32 p=base+4;
    wr32(base,type); wr16(p,dims); wr16(p+2,0x80u|(type==8 ? 256u : 0)|(vector ? 16u : 0));
    wr32(p+4,size);
    if (vector) { wr32(p+16,bounds); wr32(p+20,lower); }
    else for (u32 i=0;i<dims;++i)
        memcpy(w_ptr(p+16+8*i,8,1),w_ptr(bounds+8*(dims-i-1),8,0),8);
    u32 bytes=byte_count(p,rd32(p+16));
    u32 data=bytes<=LIMIT ? reserve(bytes) : 0;
    if (!data) { drop(base); return 0; }
    wr32(p+12,data); return p;
}

static u32 destroy(u32 p,u32 bytes)
{
    if (rd32(p+8)) return LOCKED;
    u32 data=rd32(p+12);
    if (rd32(p-4)==8) release_strings(data,data+bytes);
    drop(data); drop(p-4); return 0;
}

static u32 resize(u32 p,u32 bound,u32 bytes)
{
    if (!bound || (rd16(p+2)&16)) return BAD;
    if (rd32(p+8)) return LOCKED;
    u32 size=byte_count(p,rd32(bound));
    if (size>LIMIT) return OOM;
    u32 data=reserve(size),old=rd32(p+12);
    if (!data) return OOM;
    u32 copied=size<bytes ? size : bytes;
    if (copied) memcpy(w_ptr(data,copied,1),w_ptr(old,copied,0),copied);
    if (rd32(p-4)==8) release_strings(old+copied,old+bytes);
    memcpy(w_ptr(p+16,8,1),w_ptr(bound,8,0),8);
    wr32(p+12,data); drop(old); return 0;
}

static u32 duplicate(u32 p,u32 out,u32 bytes)
{
    if (!out) return BAD;
    wr32(out,0);
    u32 n=rd16(p),base=reserve(20+8*n);
    if (!base) return OOM;
    u32 data=reserve(bytes),src=rd32(p+12);
    if (!data) { drop(base); return OOM; }
    memcpy(w_ptr(base,20+8*n,1),w_ptr(p-4,20+8*n,0),20+8*n);
    wr32(base+12,0); wr32(base+16,data);
    if (rd32(p-4)==8) {
        for (u32 i=0;i<bytes;i+=4) if (copy_string(data+i,rd32(src+i))) {
            destroy(base+4,bytes); return OOM;
        }
    } else if (bytes) memcpy(w_ptr(data,bytes,1),w_ptr(src,bytes,0),bytes);
    wr32(out,base+4); return 0;
}

static u32 element(WApi api,u32 p,u32 indices,u32 value)
{
    u32 n=rd16(p),offset=0,size=rd32(p+4);
    if (!indices) return BAD;
    for (u32 i=0;i<n;++i) {
        u32 k=n-i-1,bound=p+16+8*i;
        u32 index=rd32(indices+k*4)-rd32(bound+4);
        if (index>=rd32(bound)) return INDEX;
        offset=offset*rd32(bound)+index;
    }
    u32 item=rd32(p+12)+size*offset;
    int bstr=rd32(p-4)==8;
    if (!value && !(bstr && api==A_SafeArrayPutElement)) return BAD;
    if (api==A_SafeArrayPtrOfIndex) { wr32(value,item); return 0; }
    if (api==A_SafeArrayGetElement) {
        if (bstr) return copy_string(value,rd32(item));
        memmove(w_ptr(value,size,1),w_ptr(item,size,0),size);
    } else if (bstr) {
        u32 prior=rd32(item),hr=copy_string(item,value);
        if (!hr && prior) drop(prior-4);
        return hr;
    } else memmove(w_ptr(item,size,1),w_ptr(value,size,0),size);
    return 0;
}

u32 w_automation(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1],r=a[2];
    if (api==A_SysReAllocString) {
        if (!p) return 0;
        u32 old=rd32(p),value=q ? w_extended(A_SysAllocString,(u32[]){q,0,0}) : 0;
        if (!value && q) return 0;
        if (old) drop(old-4);
        wr32(p,value); return 1;
    }
    if (api==A_SafeArrayCreate) return create(p,q,r,0,0);
    if (api==A_SafeArrayCreateVector) return create(p,1,r,1,q);
    if (api==A_SafeArrayGetDim) return p ? rd16(p) : 0;
    if (api==A_SafeArrayGetElemsize) return p ? rd32(p+4) : 0;
    if (!p) return api==A_SafeArrayDestroy ? 0 : BAD;
    u32 dims=rd16(p),locks=rd32(p+8);
    if (!dims || dims>16 || !(rd16(p+2)&128) || !width(rd32(p-4)) || width(rd32(p-4))!=rd32(p+4)) return BAD;
    u32 bytes=byte_count(p,rd32(p+16));
    if (bytes>LIMIT || !w_span(rd32(p+12),bytes ? bytes : 1,0)) return BAD;
    switch (api) {
    case A_SafeArrayDestroy: return destroy(p,bytes);
    case A_SafeArrayRedim: return resize(p,q,bytes);
    case A_SafeArrayCopy: return duplicate(p,q,bytes);
    case A_SafeArrayGetVartype: if (!q) return BAD; wr16(q,rd32(p-4)); return 0;
    case A_SafeArrayGetLBound: case A_SafeArrayGetUBound: {
        if (!q || q>dims) return INDEX;
        if (!r) return BAD;
        u32 bound=p+16+8*(dims-q);
        wr32(r,rd32(bound+4)+(api==A_SafeArrayGetLBound ? 0 : rd32(bound)-1)); return 0;
    }
    case A_SafeArrayLock: case A_SafeArrayAccessData:
        if (locks>=65535) return 0x8000ffffu;
        if (api==A_SafeArrayAccessData) { if (!q) return BAD; wr32(q,rd32(p+12)); }
        wr32(p+8,locks+1); return 0;
    case A_SafeArrayUnlock: case A_SafeArrayUnaccessData:
        if (!locks) return 0x8000ffffu;
        wr32(p+8,locks-1); return 0;
    case A_SafeArrayGetElement: case A_SafeArrayPutElement: case A_SafeArrayPtrOfIndex:
        return element(api,p,q,r);
    default: return BAD;
    }
}
