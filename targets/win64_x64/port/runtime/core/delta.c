#include "space.h"
#include <windows.h>
#include <direct.h>
#include <wchar.h>
#include <time.h>
#include <math.h>

static u64 math_call(Machine *m,const char *name)
{
    double x=w_double(m,0),y=w_double(m,1),z;
    float a,b,c;
    memcpy(&a,&m->cpu.ymm[0],4);memcpy(&b,&m->cpu.ymm[1],4);
    if(IS("sin")) z=sin(x);
    else if(IS("cos")) z=cos(x);
    else if(IS("tan")) z=tan(x);
    else if(IS("acos")) z=acos(x);
    else if(IS("asin")) z=asin(x);
    else if(IS("atan")) z=atan(x);
    else if(IS("atan2")) z=atan2(x,y);
    else if(IS("pow")) z=pow(x,y);
    else if(IS("log")) z=log(x);
    else if(IS("exp")) z=exp(x);
    else if(IS("floor")) z=floor(x);
    else if(IS("ceil")) z=ceil(x);
    else if(IS("round")) z=round(x);
    else if(IS("sqrt")) z=sqrt(x);
    else if(IS("fmod")) z=fmod(x,y);
    else{
        if(IS("sinf")) c=sinf(a);
        else if(IS("cosf")) c=cosf(a);
        else if(IS("tanf")) c=tanf(a);
        else if(IS("atan2f")) c=atan2f(a,b);
        else if(IS("powf")) c=powf(a,b);
        else if(IS("floorf")) c=floorf(a);
        else if(IS("roundf")) c=roundf(a);
        else return w_extra(m,name);
        memcpy(&m->cpu.ymm[0],&c,4);return 0;
    }
    memcpy(&m->cpu.ymm[0],&z,8);return 0;
}

static u64 search(Machine *m,int sort)
{
    u64 base=A(!sort),n=A(2-sort),size=A(3-sort),cmp=A(4-sort);
    if(!size || n>m->capacity/size || !n) return 0;
    if(!sort){
        u64 lo=0;
        while(lo<n){
            u64 mid=(lo+n)/2,addr=base+mid*size;
            int v=(int)w_call(m,cmp,A(0),addr,0,0);
            if(!v) return addr;
            if(v<0) n=mid;else lo=mid+1;
        }
        return 0;
    }
    u8 *buf=M(base,n*size);
    for(u64 gap=n/2;gap;gap/=2) for(u64 i=gap;i<n;i++){
        for(u64 j=i;j>=gap;j-=gap){
            u64 a=(j-gap)*size,b=j*size;
            if((s32)w_call(m,cmp,base+a,base+b,0,0)<=0) break;
            for(u64 k=0;k<size;k++){u8 t=buf[a+k];buf[a+k]=buf[b+k];buf[b+k]=t;}
        }
    }
    return 0;
}

static u64 crt(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),n=A(2),s=m->d.scratch;
    FILE *f=w_file(m,a);
    if(IS("_get_narrow_winmain_command_line")){
        u64 p=m->d.cmd;
        while(GET(p,1)>32) ++p;
        while(GET(p,1)==32) ++p;
        return p;
    }
    if(IS("qsort") || IS("bsearch")) return search(m,IS("qsort"));
    if(IS("memchr") || IS("strpbrk")){
        if(IS("memchr") && !n) return 0;
        char *start=IS("memchr")?(char *)R(a,n):STR(a);
        char *pos=IS("memchr")?memchr(start,(int)b,n):strpbrk(start,STR(b));
        return pos?a+(u64)(pos-start):0;
    }
    if(IS("strcspn")) return strcspn(STR(a),STR(b));
    if(IS("strcpy")){size_t len=strlen(STR(b))+1;memmove(M(a,len),R(b,len),len);return a;}
    if(IS("_wcsicmp")) return (u32)_wcsicmp(w_wide(m,a),w_wide(m,b));
    if(IS("_wcsnicmp")) return (u32)_wcsnicmp(w_wide(m,a),w_wide(m,b),n);
    if(IS("wcscpy_s")){
        if(!b || b>m->capacity/2 || wcslen(w_wide(m,n))>=b) return 34;
        return (u32)wcscpy_s((wchar_t *)M(a,2*b),b,w_wide(m,n));
    }
    if(IS("strtod") || IS("strtol") || IS("strtoul") || IS("strtoll") || IS("strtoull")){
        char *start=STR(a),*end;
        u64 v=0;
        if(IS("strtod")){double d=strtod(start,&end);memcpy(&m->cpu.ymm[0],&d,8);}
        else if(IS("strtol")) v=(u32)strtol(start,&end,(int)n);
        else if(IS("strtoul")) v=strtoul(start,&end,(int)n);
        else if(IS("strtoll")) v=(u64)strtoll(start,&end,(int)n);
        else v=strtoull(start,&end,(int)n);
        if(b) PUT(b,8,a+(u64)(end-start));
        return v;
    }
    if(IS("_gmtime64") || IS("_localtime64")){
        __time64_t t=(s64)GET(a,8);
        struct tm tm;
        if(_gmtime64_s(&tm,&t)) return 0;
        memcpy(M(s+192,sizeof tm),&tm,sizeof tm);return s+192;
    }
    if(IS("strftime")) return strftime((char *)M(a,b),b,STR(n),(struct tm *)R(A(3),sizeof(struct tm)));
    if(IS("strerror")) return w_copy(m,"guest error",12);
    if(IS("_fileno")) return f?(a-m->d.streams)/32:BAD64;
    if(IS("_get_osfhandle")) return a<FILES64 && m->files[a]?m->d.streams+32*a:BAD64;
    if(IS("_fseeki64")) return f?(u32)_fseeki64(f,(s64)b,(int)n):BAD64;
    if(IS("_ftelli64")) return f?(u64)_ftelli64(f):BAD64;
    if(IS("clearerr")){if(f) clearerr(f);return 0;}
    if(IS("ferror")) return f?(u32)ferror(f):1;
    if(IS("fgets")) return w_file(m,n) && (s32)b>0 && fgets((char *)M(a,U(1)),(int)b,w_file(m,n))?a:0;
    if(IS("fputs")) return w_file(m,b)?(u32)fputs(STR(a),w_file(m,b)):BAD64;
    if(IS("__intrinsic_setjmp") || IS("__intrinsic_setjmpex") || IS("_setjmp") || IS("setjmp") || IS("longjmp"))
        return w_jump(m,name);
    if(IS("terminate") || IS("DebugBreak")){m->stopped=1;m->status=3;return 0;}
    return math_call(m,name);
}

u64 w_delta(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1);
    Device *d=&m->d;
    wchar_t path[260];
    if(IS("LoadLibraryA") || IS("GetModuleHandleA")) return !a && IS("GetModuleHandleA")?m->base:w_module(m,a);
    if(IS("FreeLibrary")) return a==VKLIB64 || a==VKLIB64+8 || a==VKLIB64+16 || a==VKLIB64+24 ||
        (!(a&7) && (a-LIB64)/8<m->nlate) || w_image(m,a)!=NULL;
    if(IS("GetProcAddress")) return w_lookup(m,a,b);
    if(IS("GetCurrentDirectoryA")) return w_storage(m,name);
    if(IS("GetModuleFileNameW")) return w_module_filename(m,1);
    if(IS("GetFileAttributesW")) {
        u32 attr=w_attributes(m,a,path);
        return attr==INVALID_FILE_ATTRIBUTES?BAD64:attr;
    }
    if(IS("lstrcmpiA")) return (u32)_stricmp(STR(a),STR(A(1)));
    if(IS("lstrcmpiW")) return (u32)_wcsicmp(w_wide(m,a),w_wide(m,A(1)));
    if(IS("CreateDirectoryW") || IS("CreateDirectoryA")){
        if(w_path(m,a,IS("CreateDirectoryW"),path)){
            if(!_wmkdir(path)) return 1;
            if(GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES){PUT(d->scratch+48,4,183);return 0;}
        }
        PUT(d->scratch+48,4,5);return 0;
    }
    if(IS("SHGetKnownFolderPath")) return w_folder(m,name);
    if(IS("CoTaskMemFree")){w_free(m,a);return 0;}
    if(IS("SHParseDisplayName") || IS("SHOpenFolderAndSelectItems")) return 0x80004001;
    if(IS("GetStartupInfoW")){memset(M(a,104),0,104);PUT(a,4,104);return 0;}
    if(IS("GetCurrentThreadId")) return (u32)m->working+1;
    if(IS("GetCurrentProcessId")) return 1;
    if(IS("GetSystemTimeAsFileTime")){
        PUT(a,8,133444736000000000ull+10*(w_tick_us(d)));return 0;
    }
    if(IS("QueryPerformanceCounter")){PUT(a,8,w_tick_us(d));return 1;}
    if(IS("QueryPerformanceFrequency")){PUT(a,8,1000000);return 1;}
    if(IS("GetSystemInfo")){
        memset(M(a,48),0,48);PUT(a,2,9);PUT(a+4,4,4096);PUT(a+8,8,65536);
        PUT(a+16,8,(m->vspace?VSPACE64+w_space_size(m):ARENA64+m->capacity)-1);PUT(a+24,8,3);PUT(a+32,4,2);
        PUT(a+36,4,PROCESSOR_AMD_X8664);PUT(a+40,4,65536);PUT(a+44,2,6);return 0;
    }
    if(!strncmp(name,"Tls",3)) return w_local(m,name);
    if(IS("SwitchToThread")){w_delay(m,0);return 1;}
    if(IS("InitializeSListHead")){memset(M(a,16),0,16);return 0;}
    if(IS("CheckRemoteDebuggerPresent")){PUT(b,4,0);return 1;}
    if(IS("GetStdHandle")) return U(0)==(u32)-10?0:d->streams+(U(0)==(u32)-11?32:64);
    if(IS("CreateToolhelp32Snapshot")) return BAD64;
    if(IS("WriteConsoleA")){
        FILE *f=w_file(m,a);
        if(!f || f==stdin) return 0;
        size_t len=fwrite(R(b,U(2)),1,U(2),f);
        if(A(3)) PUT(A(3),4,len);
        return len==U(2);
    }
    if(IS("MessageBoxA")){fprintf(stderr,"%s\n",STR(b));return 1;}
    if(IS("VkKeyScanA")) return (u8)a;
    return crt(m,name);
}
