/* Deterministic UTC, C numeric conventions and the core UTF-8 codepage.
   Locale objects are guest allocations, never host locale_t handles. */
#include "ucrt.h"
#include <time.h>
#include <ctype.h>
#include <locale.h>

u64 uc_lock(Machine *m,u64 slot,int take)
{
    u64 arg=A(0);
    m->cpu.rcx=slot;
    w_threads(m,take?"EnterCriticalSection":"LeaveCriticalSection");
    m->cpu.rcx=arg;
    return 0;
}

static u64 locale_name(Machine *m,UCrt *s,const char *name)
{
    if(U(0)>5) return uc_fail(m,EINVAL,0);
    if(!s->locale[0]) strcpy(s->locale,"C");
    int wide=IS("_wsetlocale");
    if(!A(1) && !wide) return IS("setlocale")?uc_address(m,s->locale):0;
    char input[32];
    if(wide && A(1)){
        u64 n=uc_length(m,A(1),sizeof input,2);
        if(n>=sizeof input) return uc_fail(m,EINVAL,0);
        for(u64 j=0;j<=n;j++){
            u64 ch=GET(A(1)+2*j,2);
            if(ch>127) return uc_fail(m,EINVAL,0);
            input[j]=(char)ch;
        }
    }
    const char *p=wide?input:STR(A(1));
    if(!A(1)) goto output;
    if(!*p || !_stricmp(p,".utf8") || !_stricmp(p,".utf-8") || !_stricmp(p,"C.UTF-8") ||
       !_stricmp(p,".65001")) p="C.UTF-8";
    else if(_stricmp(p,"C") && _stricmp(p,"en-US") && _stricmp(p,"English_United States.1252"))
        return uc_fail(m,EINVAL,0);
    if(IS("_create_locale")){
        u64 ptr=w_alloc(m,64);
        if(!ptr) return uc_fail(m,ENOMEM,0);
        PUT(ptr,8,ptr+16);PUT(ptr+8,8,ptr+24);PUT(ptr+16,4,65001);
        memcpy(M(ptr+32,strlen(p)+1),p,strlen(p)+1);return ptr;
    }
    memmove(s->locale,p,strlen(p)+1);
    for(u32 i=1;i<6;i++) if(!U(0) || U(0)==i){
        w_free(m,s->locale_names[i]);
        s->locale_names[i]=!strcmp(s->locale,"C")?0:w_copy(m,L"en-US",12);
    }
output:
    if(wide){
        for(size_t j=0;j<=strlen(s->locale);j++) s->wide_locale[j]=(wchar_t)(u8)s->locale[j];
        return uc_address(m,s->wide_locale);
    }
    return uc_address(m,s->locale);
}

/* The STL owns and frees these results. Its time vector is opaque, so
   snapshot the category, never copy a host CRT table with nested pointers. */
static u64 names(Machine *m,UCrt *s,const char *name)
{
    static const char days[]=":Sun:Sunday:Mon:Monday:Tue:Tuesday:Wed:Wednesday:"
        "Thu:Thursday:Fri:Friday:Sat:Saturday";
    static const char months[]=":Jan:January:Feb:February:Mar:March:Apr:April:May:May:Jun:June:"
        "Jul:July:Aug:August:Sep:September:Oct:October:Nov:November:Dec:December";
    if(strstr(name,"tnames")){
        u32 english=s->locale_names[LC_TIME]!=0;
        return w_copy(m,&english,sizeof english);
    }
    const char *text=strstr(name,"days")?days:months;
    size_t len=strlen(text)+1;
    if(name[1]!='W') return w_copy(m,text,len);
    u64 p=w_alloc(m,len*2);
    if(p) for(size_t j=0;j<len;j++) PUT(p+2*j,2,(u8)text[j]);
    return p;
}

static u64 format_time(Machine *m,UCrt *s,int wide)
{
    u64 dst=A(0),cap=A(1),fmt=A(2),ptr=A(3),vec=A(4);
    u32 step=wide?2:1;
    if(!cap || cap>SIZE_MAX/step || !uc_range(m,dst,cap*step,1) ||
       !uc_range(m,ptr,sizeof(struct tm),0) || !fmt || (vec && !uc_range(m,vec,4,0)))
        return uc_fail(m,EINVAL,0);
    struct tm tm;
    memcpy(&tm,R(ptr,sizeof tm),sizeof tm);
    int english=vec?GET(vec,4)!=0:s->locale_names[LC_TIME]!=0;
    _locale_t loc=_create_locale(LC_ALL,english?"en-US":"C");
    if(!loc) return uc_fail(m,ENOMEM,0);
    size_t n=wide?_wcsftime_l((wchar_t *)M(dst,2*cap),cap,w_wide(m,fmt),&tm,loc):
                  _strftime_l((char *)M(dst,cap),cap,STR(fmt),&tm,loc);
    _free_locale(loc);
    return n;
}

u64 uc_locale(Machine *m,const char *name)
{
    UCrt *s=uc_state(m);
    if(!s) return uc_fail(m,ENOMEM,0);
    u64 a=A(0),b=A(1);
    if(!strncmp(name,"_Get",4) || !strncmp(name,"_W_Get",6)) return names(m,s,name);
    if(IS("_Strftime") || IS("_Wcsftime")) return format_time(m,s,IS("_Wcsftime"));
    if(IS("___lc_collate_cp_func")) return s->locale_names[LC_COLLATE]?65001:0;
    if(IS("_wsetlocale")) return locale_name(m,s,name);
    if(IS("_strftime_l")){
        if(!b || !uc_range(m,a,b,1) || !A(2) || !uc_range(m,A(3),sizeof(struct tm),0))
            return uc_fail(m,EINVAL,0);
        return w_delta(m,"strftime");
    }
    if(IS("_timespec32_get") || IS("_timespec64_get")){
        u32 width=IS("_timespec32_get")?4:8;
        if(U(1)!=1 || !a || !uc_range(m,a,width+4,1)) return uc_fail(m,EINVAL,0);
        u64 us=w_clock_us(&m->d);
        PUT(a,width,1700000000ull+us/1000000);
        PUT(a+width,4,(us%1000000)*1000);
        return 1;
    }
    if(IS("clock")) return m->d.ms;
    if(IS("_gmtime64_s") || IS("_localtime64_s")){
        if(!a || !b) return uc_error(m,EINVAL);
        __time64_t time=(s64)GET(b,8);
        struct tm result;
        int status=_gmtime64_s(&result,&time);
        memcpy(M(a,sizeof result),&result,sizeof result);
        return status?uc_error(m,status):0;
    }
    if(IS("_mkgmtime64")){
        if(!a) return uc_fail(m,EINVAL,BAD64);
        struct tm t;
        memcpy(&t,R(a,sizeof t),sizeof t);
        __time64_t time=_mkgmtime64(&t);
        if(time<0) return uc_fail(m,EINVAL,BAD64);
        memcpy(M(a,sizeof t),&t,sizeof t);return (u64)time;
    }
    if(IS("__daylight")) return uc_address(m,&s->daylight);
    if(IS("__timezone")) return uc_address(m,&s->timezone);
    if(IS("_tzset") || IS("__tzname")){
        if(!s->zones[0]) s->zones[0]=s->zones[1]=w_copy(m,"UTC",4);
        if(IS("_tzset")){s->daylight=s->timezone=0;return 0;}
        return uc_address(m,s->zones);
    }
    if(IS("_create_locale") || IS("setlocale")) return locale_name(m,s,name);
    if(IS("_free_locale")){if(a) uc_heap_release(m,a);return 0;}
    if(IS("___lc_locale_name_func")) return uc_address(m,s->locale_names);
    if(IS("__pctype_func")){
        if(!s->ctype[66]) for(int i=0;i<256;i++)
            s->ctype[i+1]=(u16)_isctype(i,0x1ff);
        return uc_address(m,s->ctype+1);
    }
    if(IS("__initialize_lconv_for_unsigned_char")){
        if(m->d.locale) memset(M(m->d.locale+80,8),255,8);
        return 0;
    }
    return uc_lock(m,uc_address(m,s->locale_lock),IS("_lock_locales"));
}
