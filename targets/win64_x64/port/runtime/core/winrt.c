/* COM apartments belong to the guest TEB. HSTRING header references retain
   caller-owned storage, duplicates own an independent counted UTF-16 copy. */
#include "extensions.h"
#include <windows.h>
#include <objbase.h>
#pragma comment(lib,"ole32.lib")
#define PTR 0x80004003u
#define INVALID 0x80070057u
#define NOMEM 0x8007000eu
#define UNINITIALIZED 0x800401f0u
typedef struct Runtime {u64 head,empty;u32 flags;} Runtime;
static u64 find_string(Machine *m,Runtime *s,u64 handle,u64 *prev)
{
    *prev=0;
    for(u64 p=s->head;p;p=GET(p,8)){
        if(GET(p+8,8)==handle) return p;
        *prev=p;
    }
    return 0;
}
static u64 make_string(Machine *m,Runtime *s,u64 text,u32 length,u64 ref,u64 out)
{
    if(!out) return PTR;
    PUT(out,8,0);
    if(!length) return 0;
    if(!text) return PTR;
    u64 size=2ull*length;
    if(size+48>m->capacity) return NOMEM;
    if(ref && GET(text+size,2)) return 0x80000017u; /* E_STRING_NOT_NULL_TERMINATED */
    u64 p=w_alloc(m,ref?16:42+size);
    if(!p) return NOMEM;
    u64 h=ref?ref:p+16;
    PUT(p,8,s->head);s->head=p;PUT(p+8,8,h);
    if(!ref){memcpy(M(h+24,size),R(text,size),size);text=h+24;}
    PUT(h,4,!!ref);PUT(h+4,4,length);PUT(h+8,8,0);PUT(h+16,8,text);PUT(out,8,h);
    return 0;
}
static u64 strings(Machine *m,Runtime *s,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),prev;
    if(IS("WindowsCreateString")) return make_string(m,s,a,U(1),0,c);
    if(IS("WindowsCreateStringReference")) return c?make_string(m,s,a,U(1),c,A(3)):PTR;
    u64 p=find_string(m,s,a,&prev);
    if(a && !p) return IS("WindowsGetStringRawBuffer")?0:INVALID;
    if(IS("WindowsDeleteString")){
        if(p){
            if(prev) PUT(prev,8,GET(p,8));else s->head=GET(p,8);
            w_free(m,p);
        }
        return 0;
    }
    u32 len=a?(u32)GET(a+4,4):0;
    u64 data=a?GET(a+16,8):0;
    if(IS("WindowsDuplicateString")) return make_string(m,s,data,len,0,b);
    if(IS("WindowsGetStringRawBuffer")){
        if(b) PUT(b,4,len);
        if(!data && !s->empty) s->empty=w_alloc(m,2);
        return data?data:s->empty;
    }
    if(!c) return PTR;
    if(b && !find_string(m,s,b,&prev)) return INVALID;
    u32 n=b?(u32)GET(b+4,4):0;
    u64 other=b?GET(b+16,8):0;
    s32 cmp=(len>n)-(len<n);
    for(u32 j=0;j<len && j<n;j++){
        u64 x=GET(data+2*j,2),y=GET(other+2*j,2);
        if(x!=y){cmp=x<y?-1:1;break;}
    }
    PUT(c,4,cmp);return 0;
}
static u64 prop(Machine *m,u64 a,u64 b)
{
    if(!a || !b) return PTR;
    if(a==b) return 0;
    u32 type=(u32)GET(b,2);
    u64 p=GET(b+8,8),n=0,off=8;
    switch(type){
    case VT_EMPTY:case VT_NULL:case VT_I1:case VT_UI1:case VT_I2:case VT_UI2:
    case VT_I4:case VT_UI4:case VT_I8:case VT_UI8:case VT_INT:case VT_UINT:case VT_R4:
    case VT_R8:case VT_BOOL:case VT_ERROR:case VT_DATE:case VT_FILETIME:case VT_CY:break;
    case VT_LPWSTR:if(p) n=2*(1+wcslen(w_wide(m,p)));break;
    case VT_LPSTR:if(p) n=1+strlen(STR(p));break;
    case VT_CLSID:n=16;break;
    case VT_BLOB:case VT_VECTOR|VT_UI1:off=16;n=GET(b+8,4);p=GET(b+16,8);break;
    default:return 0x80020008u;
    }
    if(n && !p) return INVALID;
    u64 copy=n?w_copy(m,R(p,n),n):0;
    if(n && !copy) return NOMEM;
    memcpy(M(a,24),R(b,24),24);
    if(n || off==16) PUT(a+off,8,copy);
    return 0;
}
u64 w_winrt(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("CoTaskMemRealloc")){
        if(!b){w_free(m,a);return 0;}
        return a?w_resize(m,a,b):w_alloc(m,b);
    }
    if(IS("IIDFromString")){
        if(!b) return PTR;
        if(!a){memset(M(b,16),0,16);return 0;}
        if(GET(a,2)!='{') return 0x800401f3u;
        GUID guid;
        HRESULT hr=IIDFromString(w_wide(m,a),&guid);
        if(SUCCEEDED(hr)) memcpy(M(b,16),&guid,16);
        return (u32)hr;
    }
    if(IS("PropVariantCopy")) return prop(m,a,b);
    u64 apt=m->cpu.gs_base+0x1a08;
    u32 count=(u32)GET(apt,4),type=(u32)GET(apt+4,4);
    if(IS("RoInitialize") || IS("CoInitializeEx") || IS("CoInitialize") || IS("OleInitialize")){
        if(IS("RoInitialize") && U(0)>1) return INVALID;
        u32 model=IS("RoInitialize")?U(0):IS("CoInitializeEx")?!(U(1)&2):0;
        if(count && type!=model) return 0x80010106u;
        PUT(apt,4,count+1);PUT(apt+4,4,model);return !!count;
    }
    if(IS("RoUninitialize") || IS("CoUninitialize") || IS("OleUninitialize")){
        if(count) PUT(apt,4,count-1);
        return 0;
    }
    if(IS("CoGetApartmentType")){
        if(!a || !b) return PTR;
        PUT(a,4,count?type:UINT32_MAX);PUT(b,4,0);return count?0:UNINITIALIZED;
    }
    if(IS("CoGetContextToken")){
        if(!a) return PTR;
        PUT(a,8,count?apt:0);return count?0:UNINITIALIZED;
    }
    Runtime *s=extension(m,X_WINRT,sizeof *s);
    if(!s) return NOMEM;
    if(!strncmp(name,"Windows",7)) return strings(m,s,name);
    if(IS("RoSetErrorReportingFlags")){s->flags=U(0);return 0;}
    if(IS("GetRestrictedErrorInfo")){if(!a) return PTR;PUT(a,8,0);return 0;}
    u64 out=IS("RoGetAgileReference")?A(3):IS("RoGetActivationFactory")?c:
            IS("RoGetBufferMarshaler")?a:b;
    if(!out) return PTR;
    PUT(out,8,0);
    if(!count) return UNINITIALIZED;
    if(IS("RoActivateInstance") || IS("RoGetActivationFactory")) return 0x80040154u;
    return 0x80004002u; /* No guest marshaling or agile-reference provider. */
}
