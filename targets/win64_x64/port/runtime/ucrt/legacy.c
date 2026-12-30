/* Legacy CRT entry points used behind the private API set. No host CRT
   pointers, host environment or current working directory cross the ABI. */
#include "ucrt.h"
#include <windows.h>
#include <ctype.h>
#include <wctype.h>
#include <time.h>

static u64 split(Machine *m,u32 step)
{
    u64 src=A(0),n=uc_length(m,src,32768,step);
    if(n>=32768) return uc_error(m,EINVAL);
    u64 drive=n>=2 && GET(src+step,step)==':'?2:0;
    u64 file=drive,ext=n;
    for(u64 i=drive;i<n;i++){
        u64 ch=GET(src+step*i,step);
        if(ch=='/' || ch=='\\'){file=i+1;ext=n;}
        else if(ch=='.') ext=i;
    }
    u64 offsets[]={0,drive,file,ext,n};
    for(u32 j=0;j<4;j++){
        u64 out=A(1+2*j),cap=A(2+2*j);
        if(!out && !cap) continue;
        if(!cap || !uc_range(m,out,step,1)) return uc_error(m,EINVAL);
        PUT(out,step,0);
    }
    for(u32 j=0;j<4;j++){
        u64 out=A(1+2*j),len=offsets[j+1]-offsets[j];
        if(!out) continue;
        if(len>=A(2+2*j)) return uc_error(m,ERANGE);
        if(!uc_range(m,out,step*(len+1),1)) return uc_error(m,EINVAL);
    }
    for(u32 j=0;j<4;j++){
        u64 out=A(1+2*j),bytes=step*(offsets[j+1]-offsets[j]);
        if(!out) continue;
        if(bytes) memmove(M(out,bytes),R(src+step*offsets[j],bytes),bytes);
        PUT(out+bytes,step,0);
    }
    return 0;
}

static u64 compose(Machine *m)
{
    u64 out=A(0),cap=A(1),n=0;
    if(!cap || !uc_range(m,out,2,1)) return uc_error(m,EINVAL);
    PUT(out,2,0);
    u64 len[4]={0};
    for(u32 j=0;j<4;j++) if(A(j+2)){
        len[j]=uc_length(m,A(j+2),32768,2);
        if(len[j]>=32768) return uc_error(m,EINVAL);
    }
    u64 dir=A(3);
    int slash=len[1] && !wcschr(L"\\/",(wchar_t)GET(dir+2*len[1]-2,2));
    int dot=len[3] && GET(A(5),2)!='.';
    u64 size=(len[0]?2:0)+len[1]+len[2]+len[3]+slash+dot;
    if(size>=cap) return uc_error(m,ERANGE);
    if(!uc_range(m,out,2*(size+1),1)) return uc_error(m,EINVAL);
    if(len[0]){PUT(out,2,GET(A(2),2));PUT(out+2,2,':');n=2;}
    for(u32 j=1;j<4;j++){
        if(j==3 && dot){PUT(out+2*n,2,'.');n++;}
        if(len[j]) memmove(M(out+2*n,2*len[j]),R(A(j+2),2*len[j]),2*len[j]);
        n+=len[j];
        if(j==1 && slash){PUT(out+2*n,2,'\\');n++;}
    }
    PUT(out+2*n,2,0);return 0;
}

static u64 dupenv(Machine *m)
{
    u64 dst=A(0),size=A(1),key=A(2);
    if(!uc_range(m,dst,8,1) || (size && !uc_range(m,size,8,1)) || !key) return uc_error(m,EINVAL);
    PUT(dst,8,0);if(size) PUT(size,8,0);
    m->cpu.rcx=key;
    u64 value=uc_environment(m,"_wgetenv");
    if(!value) return 0;
    u64 count=wcslen(w_wide(m,value))+1;
    u64 copy=w_copy(m,R(value,2*count),2*count);
    if(!copy) return uc_error(m,ENOMEM);
    PUT(dst,8,copy);if(size) PUT(size,8,count);
    return 0;
}

static u64 temporary(Machine *m,u32 step)
{
    u64 a=A(0),n=uc_length(m,a,260,step);
    if(n<6 || n>=260 || !uc_range(m,a,n*step,1)) return uc_fail(m,EINVAL,0);
    u64 tail=a+(n-6)*step;
    for(u32 j=0;j<6;j++) if(GET(tail+j*step,step)!='X') return uc_fail(m,EINVAL,0);
    wchar_t path[260];
    for(u32 i=0;i<26;i++){
        PUT(tail,step,'a'+i);
        for(u32 j=1;j<6;j++) PUT(tail+j*step,step,j==5?'1':'0');
        if(!w_path(m,a,step==2,path)) return uc_fail(m,EACCES,0);
        if(GetFileAttributesW(path)==INVALID_FILE_ATTRIBUTES) return a;
    }
    return uc_fail(m,EEXIST,0);
}

u64 uc_legacy(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),d=A(3);
    if(IS("_calloc_base")) return uc_heap(m,"calloc");
    if(IS("_seh_filter_dll")) return 0; /* EXCEPTION_CONTINUE_SEARCH */
    if(IS("_wdupenv_s")) return dupenv(m);
    if(IS("_wmakepath_s")) return compose(m);
    if(IS("_splitpath_s") || IS("_wsplitpath_s")) return split(m,IS("_splitpath_s")?1:2);
    if(IS("_mktemp") || IS("_wmktemp")) return temporary(m,IS("_mktemp")?1:2);
    if(IS("_ftime64")){
        if(!uc_range(m,a,16,1)) return uc_error(m,EINVAL);
        PUT(a,8,1700000000+m->d.ms/1000);PUT(a+8,8,m->d.ms%1000);return 0;
    }
    if(IS("_utime64")) return uc_fail(m,EACCES,BAD64);
    if(IS("_wctime64")){
        UCrt *s=uc_state(m);
        if(!s || !uc_range(m,a,8,0)) return uc_fail(m,EINVAL,0);
        __time64_t v=(s64)GET(a,8);
        struct tm t;
        wchar_t *text=s->thread[m->working].ctime;
        if(_gmtime64_s(&t,&v) || _wasctime_s(text,26,&t)) return uc_fail(m,EINVAL,0);
        return uc_address(m,text);
    }
    if(IS("_ecvt_s")){
        int decimal=0,sign=0;
        if(!b || !uc_range(m,a,b,1) || U(3)>348 || !uc_range(m,A(4),4,1) ||
           !uc_range(m,A(5),4,1)) return uc_error(m,EINVAL);
        char text[352];
        int error=_ecvt_s(text,sizeof text,w_double(m,2),(int)d,&decimal,&sign);
        PUT(a,1,0);
        if(error || strlen(text)>=b) return uc_error(m,error?error:ERANGE);
        memcpy(M(a,strlen(text)+1),text,strlen(text)+1);
        PUT(A(4),4,decimal);PUT(A(5),4,sign);return 0;
    }
    if(IS("wmemcpy_s")){
        if(!d) return 0;
        if(b>m->capacity/2 || !uc_range(m,a,2*b,1)) return uc_error(m,EINVAL);
        if(d>b || !uc_range(m,c,2*d,0)){
            memset(M(a,2*b),0,2*b);return uc_error(m,d>b?ERANGE:EINVAL);
        }
        memmove(M(a,2*d),R(c,2*d),2*d);return 0;
    }
    if(IS("__isascii")) return U(0)<128;
    if(IS("iswprint")) return (u32)iswprint((wint_t)a);
    if(IS("_mbscmp")) return (u32)strcmp(STR(a),STR(b));
    if(IS("_mbstrlen")){
        int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,STR(a),-1,NULL,0);
        if(!count) return uc_fail(m,EILSEQ,BAD64);
        u64 n=0;
        for(const char *p=STR(a);*p;p++) n+=(*p&0xc0)!=0x80;
        return n;
    }
    if(IS("_atoi64")) return (u64)_atoi64(STR(a));
    if(IS("_ltoa")){
        char text[36];
        if(U(2)<2 || U(2)>36 || _ltoa_s((long)a,text,sizeof text,(int)c)) return uc_fail(m,EINVAL,0);
        size_t size=strlen(text)+1;
        if(!uc_range(m,b,size,1)) return uc_fail(m,EINVAL,0);
        memcpy(M(b,size),text,size);return b;
    }
    int safe=IS("_strlwr_s");
    u32 step=IS("_wcslwr")?2:1;
    u64 n=uc_length(m,a,safe?b:BAD64,step);
    if(n==BAD64 || (safe && n==b) || !uc_range(m,a,(n+1)*step,1)){
        if(safe && b && uc_range(m,a,1,1)) PUT(a,1,0);
        return uc_fail(m,EINVAL,safe?EINVAL:0);
    }
    for(u64 i=0;i<n;i++){
        u64 at=a+i*step;
        if(step==1) PUT(at,1,tolower((u8)GET(at,1)));
        else PUT(at,2,towlower((wint_t)GET(at,2)));
    }
    return safe?0:a;
}
