/* OLEAUT32 x64 ABI. No COM pointers, descriptor fields or allocations on
   the host. Bounds in the descriptor run opposite to API dimension numbers. */
#include "w64.h"
#include <windows.h>
#include <oleauto.h>
#include <math.h>
#include <wchar.h>

_Static_assert(sizeof(VARIANT)==24 && offsetof(SAFEARRAY,rgsabound)==24,"Win64 automation");
static const u32 BAD_TYPE=0x80020008u, MISMATCH=0x80020005u, LOCKED=0x8002000du,
       BAD_INDEX=0x8002000bu, INVALID=0x80070057u, NOMEM=0x8007000eu;
static u64 bstr(Machine *m,u64 text,u64 n)
{
    if(n>0x7ffffffd) return 0;
    u64 raw=w_alloc(m,n*2+6);
    if(!raw) return 0;
    PUT(raw,4,n*2);
    if(n && text) memcpy(M(raw+4,n*2),R(text,n*2),n*2);
    return raw+4;
}
static int release_string(Machine *m,u64 s)
{
    if(!s) return 1;
    u64 raw=s-4;
    if(raw<HEAP64+16 || raw>=m->d.brk || (raw&15) || !w_try_ptr(m,raw-16,20,0)) return 0;
    u64 size=GET(raw-16,8);
    if(size>m->d.brk-raw || GET(raw,4)+6>size) return 0;
#if defined(W64_PROCESS_INFO) || defined(W64_UCRT)
    if(GET(raw-8,8)!=BAD64) return 0;
#endif
    w_free(m,raw);return 1;
}
static u64 duplicate(Machine *m,u64 s)
{
    return s?bstr(m,s,GET(s-4,4)/2):0;
}
static u32 width(u32 type)
{
    switch(type){
    case VT_I1:case VT_UI1:return 1;
    case VT_BOOL:case VT_I2:case VT_UI2:return 2;
    case VT_I4:case VT_UI4:case VT_R4:case VT_INT:case VT_UINT:case VT_ERROR:return 4;
    case VT_I8:case VT_UI8:case VT_R8:case VT_DATE:case VT_CY:case VT_BSTR:return 8;
    case VT_DECIMAL:return 16;
    case VT_VARIANT:return 24;
    default:return 0;
    }
}
static u64 create(Machine *m,u32 type,u32 dims,const SAFEARRAYBOUND *bounds,int vector)
{
    u32 bytes=width(type);
    if(!bytes || !dims || dims>64) return 0;
    u64 total=bytes;
    for(u32 i=0;i<dims;i++){
        u32 n=bounds[i].cElements;
        if(n && total>m->capacity/n) return 0;
        total*=n;
    }
    u64 raw=w_alloc(m,40+8*dims);
    if(!raw) return 0;
    u64 p=raw+16,data=w_alloc(m,total);
    if(!data){w_free(m,raw);return 0;}
    u32 flags=FADF_HAVEVARTYPE|(vector?FADF_FIXEDSIZE:0);
    if(type==VT_BSTR) flags|=FADF_BSTR;
    if(type==VT_VARIANT) flags|=FADF_VARIANT;
    /* Private prefix records ownership separately from the public descriptor. */
    PUT(raw,8,data);PUT(raw+8,4,0x41525259);
    PUT(p-4,4,type);PUT(p,2,dims);PUT(p+2,2,flags);PUT(p+4,4,bytes);PUT(p+16,8,data);
    for(u32 i=0;i<dims;i++) memcpy(M(p+24+8*i,8),bounds+dims-1-i,8);
    return p;
}
static int valid_array(Machine *m,u64 p)
{
    if(p<HEAP64+32 || (p&15) || p+32<p || p+32>m->d.top ||
       !w_permits(m,p-16-ARENA64,0) || GET(p-8,4)!=0x41525259) return 0;
    u64 data=GET(p-16,8),dims=GET(p,2),bytes=width((u32)GET(p-4,4));
    if(!bytes || !dims || dims>64 || GET(p-32,8)<40+8*dims || bytes!=GET(p+4,4) ||
       data<HEAP64+16 || data>=m->d.top || (data&15) || GET(p+16,8)!=data) return 0;
    u64 capacity=GET(data-16,8);
    if(capacity>m->d.top-data) return 0;
    for(u32 i=0;i<dims;i++){
        u64 n=GET(p+24+8*i,4);
        if(n && bytes>capacity/n) return 0;
        bytes*=n;
    }
    return 1;
}
static u64 count(Machine *m,u64 p)
{
    u64 n=1;
    for(u32 i=0;i<GET(p,2);i++) n*=GET(p+24+8*i,4);
    return n;
}
static u32 destroy(Machine *,u64,u32);
static u32 copy_array(Machine *,u64,u64,u32);
static u32 clear(Machine *m,u64 v,u32 depth)
{
    if(depth>32 || !w_try_ptr(m,v,24,1)) return INVALID;
    u32 t=(u32)GET(v,2);
    u64 data=GET(v+8,8);
    if(!(t&VT_BYREF)){
        if(t&VT_ARRAY){
            u32 hr=destroy(m,data,depth+1);
            if(hr) return hr;
        }else if(t==VT_BSTR){if(!release_string(m,data)) return INVALID;}
        else if(t>VT_NULL && !width(t)) return BAD_TYPE;
    }
    memset(M(v,24),0,24);return 0;
}
static u32 destroy(Machine *m,u64 p,u32 depth)
{
    if(!p) return 0;
    if(depth>32 || !valid_array(m,p)) return INVALID;
    if(GET(p+8,4)) return LOCKED;
    u64 data=GET(p+16,8),n=count(m,p),t=GET(p-4,4);
    if(t==VT_BSTR || t==VT_VARIANT) for(u64 i=0;i<n;i++){
        if(t==VT_BSTR){
            u64 s=GET(data+8*i,8);
            if(s) w_free(m,s-4);
        }else{
            u32 hr=clear(m,data+24*i,depth+1);
            if(hr) return hr;
        }
    }
    PUT(p-8,4,0);w_free(m,data);w_free(m,p-16);return 0;
}
static u32 copy_variant(Machine *m,u64 dst,u64 src,u32 depth)
{
    if(!src || !dst || depth>32) return INVALID;
    if(src==dst) return 0;
    u32 t=(u32)GET(src,2);
    u64 value=GET(src+8,8);
    if(!(t&VT_BYREF) && !(t&VT_ARRAY) && t>VT_NULL && !width(t)) return BAD_TYPE;
    u64 tmp=w_copy(m,R(src,24),24);
    if(!tmp) return NOMEM;
    u32 hr=0;
    if(!(t&VT_BYREF) && value){
        if(t&VT_ARRAY){
            PUT(tmp+8,8,0);
            hr=copy_array(m,tmp+8,value,depth+1);
        }else if(t==VT_BSTR){
            u64 s=duplicate(m,value);
            PUT(tmp+8,8,s);if(!s) hr=NOMEM;
        }
    }
    if(!hr) hr=clear(m,dst,depth);
    if(hr) clear(m,tmp,depth);
    else memcpy(M(dst,24),R(tmp,24),24);
    w_free(m,tmp);return hr;
}
static u32 put(Machine *m,u32 t,u64 dest,u64 src,u32 depth)
{
    if(t==VT_BSTR){
        u64 old=GET(dest,8),s=duplicate(m,src);
        if(src && !s) return NOMEM;
        if(old) w_free(m,old-4);
        PUT(dest,8,s);return 0;
    }
    if(t==VT_VARIANT) return copy_variant(m,dest,src,depth+1);
    if(!src) return INVALID;
    u32 size=width(t);
    memmove(M(dest,size),R(src,size),size);return 0;
}
static u32 copy_array(Machine *m,u64 out,u64 src,u32 depth)
{
    if(!valid_array(m,src)) return INVALID;
    u32 dims=(u32)GET(src,2),t=(u32)GET(src-4,4);
    SAFEARRAYBOUND bounds[64];
    if(dims>64 || depth>32) return INVALID;
    for(u32 i=0;i<dims;i++) memcpy(bounds+dims-i-1,R(src+24+8*i,8),8);
    u64 dst=create(m,t,dims,bounds,0);
    if(!dst) return NOMEM;
    PUT(out,8,dst);
    u64 n=count(m,src),from=GET(src+16,8),to=GET(dst+16,8);
    if(t!=VT_VARIANT && t!=VT_BSTR){
        if(n) memcpy(M(to,n*width(t)),R(from,n*width(t)),n*width(t));
        return 0;
    }
    for(u64 i=0;i<n;i++){
        u32 hr=put(m,t,to,t==VT_BSTR?GET(from,8):from,depth);
        if(hr) return hr;
        from+=width(t);to+=width(t);
    }
    return 0;
}
/* Scalar conversions only. No IDispatch invocation or host locale state. */
static u32 change(Machine *m,u64 dst,u64 src,u32 flags,u32 type)
{
    if(!src || !dst) return INVALID;
    u32 t=(u32)GET(src,2);
    if(t==type) return copy_variant(m,dst,src,0);
    u64 raw=GET(src+8,8);
    double value=0;
    switch(t){
    case VT_EMPTY:break;
    case VT_I1:value=(s8)raw;break;
    case VT_I2:case VT_BOOL:value=(s16)raw;break;
    case VT_UI1:value=(u8)raw;break;
    case VT_UI2:value=(u16)raw;break;
    case VT_I4:case VT_INT:value=(s32)raw;break;
    case VT_UI4:case VT_UINT:value=(u32)raw;break;
    case VT_I8:value=(double)(s64)raw;break;
    case VT_UI8:value=(double)raw;break;
    case VT_R4:{float f;memcpy(&f,&raw,4);value=f;break;}
    case VT_R8:memcpy(&value,&raw,8);break;
    case VT_BSTR:{
        const wchar_t *s=raw?w_wide(m,raw):L"";
        if(type==VT_BOOL && !_wcsicmp(s,L"true")) value=-1;
        else if(type!=VT_BOOL || _wcsicmp(s,L"false")){
            wchar_t *end;
            value=wcstod(s,&end);
            if(s==end || end[wcsspn(end,L" \t\r\n")]) return MISMATCH;
        }
        break;
    }
    default:return MISMATCH;
    }
    if(!isfinite(value)) return 0x8002000a;
    u64 result=0;
    if(type==VT_BSTR){
        wchar_t buf[64];
        if(t==VT_EMPTY) buf[0]=0;
        else if(t==VT_BOOL && (flags&2)) wcscpy(buf,value?L"True":L"False");
        else if(t==VT_I8) swprintf(buf,64,L"%lld",(s64)raw);
        else if(t==VT_UI8) swprintf(buf,64,L"%llu",raw);
        else swprintf(buf,64,L"%.15g",value);
        size_t bytes=2*wcslen(buf);
        result=bstr(m,0,bytes/2);
        if(!result) return NOMEM;
        memcpy(M(result,bytes+2),buf,bytes+2);
    }else if(type==VT_BOOL) result=value?65535:0;
    else if(type==VT_R8) memcpy(&result,&value,8);
    else if(type==VT_R4){float f=(float)value;memcpy(&result,&f,4);}
    else if((type>=VT_I1 && type<=VT_UINT) || type==VT_I2 || type==VT_I4){
        int sign=type==VT_I1 || type==VT_I2 || type==VT_I4 || type==VT_INT || type==VT_I8;
        double limit=ldexp(1,(int)width(type)*8-sign);
        value=nearbyint(value);
        if(value>=limit || value<(sign?-limit:0)) return 0x8002000a;
        result=sign?(u64)(s64)value:(u64)value;
    }else return MISMATCH;
    u32 hr=clear(m,dst,0);
    if(hr){if(type==VT_BSTR) w_free(m,result-4);return hr;}
    PUT(dst,2,type);PUT(dst+8,width(type),result);return 0;
}
u64 w_automation(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("SysAllocString")) return a?bstr(m,a,wcslen(w_wide(m,a))):0;
    if(IS("SysFreeString")){release_string(m,a);return 0;}
    if(IS("VariantInit")){if(w_try_ptr(m,a,24,1)) PUT(a,2,0);return 0;}
    if(IS("SetErrorInfo")) return a?INVALID:b?0x80004001u:0;
    if(IS("VariantClear")) return clear(m,a,0);
    if(IS("SysAllocStringLen")) return bstr(m,a,U(1));
    if(IS("SysStringLen")) return a?GET(a-4,4)/2:0;
    if(IS("VariantCopy")) return copy_variant(m,a,b,0);
    if(IS("VariantChangeType")) return change(m,a,b,(u16)c,(u16)A(3));
    if(IS("GetErrorInfo")){if(a || !b) return INVALID;PUT(b,8,0);return 1;}
    if(IS("SafeArrayCreateVector")){
        SAFEARRAYBOUND bound={U(2),(LONG)b};
        return create(m,(u16)a,1,&bound,1);
    }
    if(IS("SafeArrayCreate")) return c && U(1)<=64?
        create(m,(u16)a,U(1),(const SAFEARRAYBOUND *)R(c,8ull*U(1)),0):0;
    if(IS("SafeArrayDestroy")) return destroy(m,a,0);
    if(!valid_array(m,a)) return IS("SafeArrayGetDim")?0:INVALID;
    if(IS("SafeArrayGetDim")) return GET(a,2);
    u32 dims=(u32)GET(a,2),locks=(u32)GET(a+8,4);
    u64 data=GET(a+16,8);
    if(IS("SafeArrayUnaccessData")){
        if(!locks) return 0x8000ffff;
        PUT(a+8,4,locks-1);return 0;
    }
    if(!b) return INVALID;
    if(IS("SafeArrayGetVartype")){PUT(b,2,GET(a-4,2));return 0;}
    if(IS("SafeArrayAccessData")){
        if(locks>=65535) return 0x8000ffff;
        PUT(a+8,4,locks+1);PUT(b,8,data);return 0;
    }
    if(IS("SafeArrayGetUBound") || IS("SafeArrayGetLBound")){
        if(!c) return INVALID;
        if(!U(1) || U(1)>dims) return BAD_INDEX;
        u64 bound=a+24+8*(dims-U(1)),low=GET(bound+4,4);
        PUT(c,4,IS("SafeArrayGetLBound")?low:low+GET(bound,4)-1);return 0;
    }
    u64 offset=0;
    for(u32 i=0;i<dims;i++){
        u64 bound=a+24+8*i,n=GET(bound,4);
        u32 index=(u32)(GET(b+4*(dims-i-1),4)-GET(bound+4,4));
        if(index>=n) return BAD_INDEX;
        offset=offset*n+index;
    }
    u64 dest=data+offset*GET(a+4,4);
    if(IS("SafeArrayPtrOfIndex")){if(!c) return INVALID;PUT(c,8,dest);return 0;}
    return put(m,(u32)GET(a-4,2),dest,c,0);
}
