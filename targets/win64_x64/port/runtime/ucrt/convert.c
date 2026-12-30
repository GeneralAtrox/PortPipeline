#include "ucrt.h"
#include <windows.h>

u64 uc_widen(Machine *m,u64 a)
{
    if(!a) return 0;
    const char *p=STR(a);
    int len=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,p,-1,NULL,0);
    if(!len) return 0;
    u64 out=w_alloc(m,2ull*len);
    if(out) MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,p,-1,(wchar_t *)M(out,2ull*len),len);
    return out;
}

static u64 integer_text(Machine *m,const char *name)
{
    int wide=strstr(name,"tow")!=NULL,big=strstr(name,"64")!=NULL;
    u64 out=A(1),cap=A(2),value=big?A(0):U(0);
    u32 step=wide?2:1,base=U(3);
    if(!cap || !uc_range(m,out,step,1)) return uc_error(m,EINVAL);
    PUT(out,step,0);
    if(base<2 || base>36) return uc_error(m,EINVAL);
    int sign=base==10 && (big?(s64)value<0:(s32)value<0);
    if(sign) value=big?0-value:(u32)(0-value);
    char buf[66];u32 n=0;
    do{buf[n++]="0123456789abcdefghijklmnopqrstuvwxyz"[value%base];value/=base;}while(value);
    if(sign) buf[n++]='-';
    if(n>=cap) return uc_error(m,ERANGE);
    if(!uc_range(m,out,step*(n+1),1)) return uc_error(m,EINVAL);
    for(u32 i=0;i<n;i++) PUT(out+step*i,step,buf[n-1-i]);
    PUT(out+step*n,step,0);return 0;
}

static u64 narrow(Machine *m)
{
    u64 count=A(0),dst=A(1),cap=A(2),src=A(3),limit=A(4);
    if(count) PUT(count,8,0);
    if(!src || (!!dst!=!!cap)) return uc_error(m,EINVAL);
    const wchar_t *text=w_wide(m,src);
    u64 n=0;
    if(dst) PUT(dst,1,0);
    while(*text && n<limit){
        char bytes[4];
        int units=IS_HIGH_SURROGATE(*text) && text[1]?2:1;
        int len=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text,units,bytes,4,NULL,NULL);
        if(!len) return uc_error(m,EILSEQ);
        if(n+(u32)len>limit) break;
        if(dst && n+(u32)len>=cap){
            if(limit==BAD64){PUT(dst+n,1,0);if(count) PUT(count,8,n+1);return 80;}
            PUT(dst,1,0);return uc_error(m,ERANGE);
        }
        if(dst) memcpy(M(dst+n,len),bytes,(size_t)len);
        n+=(u32)len;text+=units;
    }
    if(dst) PUT(dst+n,1,0);
    if(count) PUT(count,8,n+1);
    return 0;
}

u64 uc_convert(Machine *m,const char *name)
{
    if(IS("wcstombs_s")) return narrow(m);
    if(strstr(name,"toa_s") || strstr(name,"tow_s")) return integer_text(m,name);
    u64 a=A(0),b=A(1),value=0;
    int simple=IS("atoll") || !strncmp(name,"_wto",4);
    int base=simple?10:(int)A(2),wide=strchr(name,'w')!=NULL;
    int single=IS("_strtof_l") || IS("strtof") || IS("wcstof");
    int real=single || IS("wcstod") || IS("_wtof") || IS("_strtod_l") || IS("strtod");
    if(!a || (!real && base && (base<2 || base>36))) return uc_fail(m,EINVAL,0);
    int saved=errno;
    errno=0;
    double x=0;
    if(wide){
        wchar_t *p=w_wide(m,a),*end;
        if(single){float f=wcstof(p,&end);memcpy(m->cpu.ymm,&f,4);}
        else if(real) x=wcstod(p,&end);
        else if(IS("wcstol") || IS("_wtoi")) value=(u32)wcstol(p,&end,base);
        else if(IS("wcstoul")) value=wcstoul(p,&end,base);
        else if(IS("_wcstoui64") || IS("wcstoull")) value=wcstoull(p,&end,base);
        else value=(u64)wcstoll(p,&end,base);
        if(!simple && b) PUT(b,8,a+2ull*(end-p));
    }else{
        char *p=STR(a),*end;
        if(single){
            float f=strtof(p,&end);memcpy(m->cpu.ymm,&f,4);
        }else if(real) x=strtod(p,&end);
        else if(IS("_strtol_l") || IS("strtol")) value=(u32)strtol(p,&end,base);
        else if(IS("strtoul")) value=strtoul(p,&end,base);
        else if(IS("_strtoui64") || IS("_strtoui64_l") || IS("strtoull")) value=strtoull(p,&end,base);
        else value=(u64)strtoll(p,&end,base);
        if(!simple && b) PUT(b,8,a+(u64)(end-p));
    }
    if(real && !single) memcpy(m->cpu.ymm,&x,8);
    int error=errno;
    errno=saved;
    return error?uc_fail(m,error,value):value;
}
