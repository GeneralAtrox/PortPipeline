#include "space.h"
#include <windows.h>
#include <math.h>
#include <ctype.h>
#include <wctype.h>
#include <time.h>
#include <sys/stat.h>

static u64 path_arg(Machine *m,u64 a)
{
    wchar_t path[260];
    int n=MultiByteToWideChar(CP_UTF8,0,STR(a),-1,path,260);
    return n?w_copy(m,path,2ull*n):0;
}
static u64 legacy(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),s=m->d.scratch;
    FILE *f=w_file(m,a);
    if(IS("__getmainargs")){
        PUT(a,4,m->d.argc);PUT(b,8,m->d.argv);PUT(c,8,GET(s+24,8));return 0;
    }
    if(IS("__iob_func")) return m->d.streams;
    if(IS("___lc_codepage_func")) return CP_UTF8;
    if(IS("___mb_cur_max_func")) return 4;
    if(IS("__doserrno")) return s+48;
    if(IS("_getpid")) return 1;
    if(IS("_onexit")) return a;
    if(IS("__dllonexit")){
        /* MSVCRT owns a two-pointer vector, unlike UCRT's three-pointer table. */
        if(!a || !b || !c || b==c) return 0;
        u64 first=GET(b,8),last=GET(c,8);
        if(first<HEAP64+16 || first>=m->d.brk || (first&15) || last<first ||
           (last&7) || last>m->d.brk || last-first>GET(first-16,8)) return 0;
        u64 bytes=last-first,next=w_resize(m,first,bytes+8);
        if(!next) return 0;
        PUT(next+bytes,8,a);PUT(b,8,next);PUT(c,8,next+bytes+8);
        return a;
    }
    if(IS("_amsg_exit")){m->stopped=1;m->status=3;return 0;}
    if(IS("_aligned_malloc")){
        if(b<8 || b>65536 || (b&(b-1)) || a>m->capacity-b) return 0;
        u64 mem=w_alloc(m,a+b);
        if(!mem) return 0;
        u64 addr=(mem+b)&~(b-1);
        PUT(addr-8,8,mem);return addr;
    }
    if(IS("_aligned_free")){if(a) w_free(m,GET(a-8,8));return 0;}
    if(IS("setlocale")) return w_copy(m,"C",2);
    if(IS("atol")) return (u32)atol(STR(a));
    if(IS("isalnum")) return (u32)isalnum((u8)a);
    if(IS("iscntrl")) return (u32)iscntrl((u8)a);
    if(IS("islower")) return (u32)islower((u8)a);
    if(IS("isupper")) return (u32)isupper((u8)a);
    if(IS("iswctype")) return (u32)iswctype((wint_t)a,(wctype_t)b);
    if(IS("towlower")) return towlower((wint_t)a);
    if(IS("towupper")) return towupper((wint_t)a);
    if(IS("strcoll")) return (u32)strcmp(STR(a),STR(b));
    if(IS("strcat")){
        size_t len=strlen(STR(a)),n=strlen(STR(b))+1;
        memcpy(M(a+len,n),R(b,n),n);return a;
    }
    if(IS("wcscpy")){
        size_t len=2*(wcslen(w_wide(m,b))+1);
        memcpy(M(a,len),R(b,len),len);return a;
    }
    if(IS("wcscmp") || IS("wcscoll")) return (u32)wcscmp(w_wide(m,a),w_wide(m,b));
    if(IS("strxfrm")) return strxfrm(a?(char *)M(a,c):NULL,STR(b),c);
    if(IS("wcsxfrm")) return wcsxfrm(a?(wchar_t *)M(a,c*2):NULL,w_wide(m,b),c);
    if(IS("mbstowcs")) return mbstowcs(a?(wchar_t *)M(a,c*2):NULL,STR(b),c);
    if(IS("_ultoa")){
        char out[36];
        if(c<2 || c>36 || _ultoa_s(U(0),out,sizeof out,(int)c)) return 0;
        memcpy(M(b,strlen(out)+1),out,strlen(out)+1);return b;
    }
    if(IS("_ctime64")){
        __time64_t t=(s64)GET(a,8);
        return _ctime64_s((char *)M(s+256,32),32,&t)?0:s+256;
    }
    if(IS("_mktime64")) return (u64)_mkgmtime64((struct tm *)M(a,sizeof(struct tm)));
    if(IS("wcsftime")) return wcsftime((wchar_t *)M(a,2*b),b,w_wide(m,c),(struct tm *)R(A(3),sizeof(struct tm)));
    if(IS("log10") || IS("sinh") || IS("_hypot") || IS("frexp") || IS("_difftime64")){
        double x=w_double(m,0),z;
        int exp=0;
        if(IS("frexp")){z=frexp(x,&exp);PUT(b,4,exp);}
        else if(IS("_difftime64")) z=(double)(s64)a-(double)(s64)b;
        else z=IS("log10")?log10(x):IS("sinh")?sinh(x):hypot(x,w_double(m,1));
        memcpy(&m->cpu.ymm[0],&z,8);return 0;
    }
    if(IS("fopen") || IS("CreateFileA")){
        wchar_t mode[16];
        if(IS("fopen") && !MultiByteToWideChar(CP_UTF8,0,STR(b),-1,mode,16)) return 0;
        u64 path=path_arg(m,a);
        if(IS("CreateFileA") && path){
            m->cpu.rcx=path;u64 h=w_files(m,"CreateFileW");m->cpu.rcx=a;
            w_free(m,path);return h;
        }
        u64 v=path?w_open(m,path,mode):0;
        w_free(m,path);return !v && IS("CreateFileA")?BAD64:v;
    }
    if(IS("_stat64") || IS("_wstat64") || IS("_waccess")){
        wchar_t path[260];
        u64 w=IS("_stat64")?path_arg(m,a):a;
        int ok=w && w_path(m,w,0,path);
        if(IS("_stat64")) w_free(m,w);
        if(!ok) return BAD64;
        if(IS("_waccess")) return GetFileAttributesW(path)==INVALID_FILE_ATTRIBUTES?BAD64:0;
        struct _stat64 st;
        if(_wstat64(path,&st)) return BAD64;
        if(m->steady) st.st_atime=st.st_mtime=st.st_ctime=1700000000;
        memcpy(M(b,sizeof st),&st,sizeof st);return 0;
    }
    if(IS("getc")) return f?(u32)getc(f):BAD64;
    if(IS("getwc")) return f?getwc(f):0xffff;
    if(IS("putc") || IS("putwc") || IS("ungetwc")){
        f=w_file(m,b);
        return !f?BAD64:IS("putc")?(u32)putc((int)a,f):IS("putwc")?putwc((wchar_t)a,f):ungetwc((wint_t)a,f);
    }
    if(IS("rewind")){if(f) rewind(f);return 0;}
    if(IS("fgetpos")){if(!f) return BAD64;PUT(b,8,_ftelli64(f));return 0;}
    if(IS("fsetpos")) return f?(u32)_fseeki64(f,(s64)GET(b,8),SEEK_SET):BAD64;
    if(IS("_fdopen") || IS("_filelengthi64") || IS("_lseeki64") || IS("_read") || IS("_fstat64")){
        if(a>=FILES64 || !m->files[a]) return IS("_fdopen")?0:BAD64;
        f=m->files[a];
        if(IS("_fdopen")) return m->d.streams+a*32;
        if(IS("_read")) return fread(M(b,U(2)),1,U(2),f);
        if(IS("_lseeki64")) return _fseeki64(f,(s64)b,(int)c)?BAD64:(u64)_ftelli64(f);
        s64 pos=_ftelli64(f);_fseeki64(f,0,SEEK_END);s64 len=_ftelli64(f);_fseeki64(f,pos,SEEK_SET);
        if(IS("_fstat64")){struct _stat64 st={0};st.st_size=len;memcpy(M(b,sizeof st),&st,sizeof st);return 0;}
        return (u64)len;
    }
    if(IS("_vsnwprintf")) return BAD64;
    if(IS("_snprintf") || IS("_vsnprintf") || IS("sprintf") || IS("fprintf") || IS("printf") ||
       IS("sscanf") || IS("vfprintf")) return w_legacy(m,name);
    return w_storage(m,name);
}
/* A mutex is {free,3,owner,count}. The owner is a thread handle, 1 for the
   main thread. Its owner may take it again; a dead owner has abandoned it. */
static u64 thread_id(Machine *m){return m->working?m->d.jobs[m->working-1].handle:1;}
static int mutex_ready(Machine *m,u64 h,int take)
{
    u64 owner=GET(h+8,8),self=thread_id(m);
    if(!GET(h,4) && owner!=self){
        for(int i=0;i<WORKERS64;i++) if(m->d.jobs[i].handle==owner) return 0;
        if(owner==1) return 0;
        PUT(h+16,4,0);
    }
    if(take){PUT(h,4,0);PUT(h+8,8,self);PUT(h+16,4,GET(h+16,4)+1);}
    return 1;
}
static u64 mutex(Machine *m,const char *name)
{
    u64 h=A(0);
    if(!IS("ReleaseMutex")){
        h=w_alloc(m,24);
        if(!h) return 0;
        PUT(h,4,1);PUT(h+4,4,3);
        if(U(1)) mutex_ready(m,h,1);
        return w_named(m,h,A(2),3,IS("CreateMutexW"));
    }
    if(h<ARENA64 || h>m->d.brk-24 || GET(h+4,4)!=3 || GET(h,4) || GET(h+8,8)!=thread_id(m)){
        PUT(m->d.scratch+48,4,288);return 0; /* ERROR_NOT_OWNER */
    }
    u32 left=(u32)GET(h+16,4)-1;
    PUT(h+16,4,left);if(!left) PUT(h,4,1);
    return 1;
}
int w_ready(Machine *m,u64 h,int take)
{
    w_tick_timer(m,h);
    if(h>=ARENA64 && h<=m->d.brk-24 && GET(h+4,4)==3) return mutex_ready(m,h,take);
    if(h<ARENA64 || h>m->d.brk-8 || !GET(h,4)) return 0;
    if(take){
        if(GET(h+4,4)==2) PUT(h,4,GET(h,4)-1);
        else if(!GET(h+4,4)) PUT(h,4,0);
    }
    return 1;
}
u64 w_extra(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),s=m->d.scratch;
    if(!strncmp(name,"Rtl",3) || strstr(name,"Exception")) return w_exception(m,name);
    if(IS("SetLastError")){PUT(s+48,4,a);return 0;}
    if(IS("GetTickCount") || IS("timeGetTime")) return m->d.ms++;
    if(IS("CreateMutexA") || IS("CreateMutexW") || IS("ReleaseMutex")) return mutex(m,name);
    if(IS("GetCurrentThread")) return BAD64-1;
    if(IS("SetConsoleTextAttribute")) return 1;
    if(IS("GetModuleHandleExW") || IS("GetModuleHandleExA")){
        const WModule *p=(a&4)?w_image(m,b):NULL;
        u64 v=(a&4)?(p?m->base+p->offset:0):!b?m->base:IS("GetModuleHandleExA")?w_module(m,b):w_module_w(m,b);
        if(v) PUT(c,8,v);
        return v!=0;
    }
    if(IS("CreateEventW")){u64 h=w_alloc(m,8);PUT(h,4,c);PUT(h+4,4,b);return w_named(m,h,A(3),1,1);}
    if(IS("CreateSemaphoreA") || IS("CreateSemaphoreW")){
        if(!c || b>c || c>0x7fffffff) return 0;
        u64 h=w_alloc(m,16);PUT(h,4,b);PUT(h+4,4,2);PUT(h+8,4,c);return w_named(m,h,A(3),2,IS("CreateSemaphoreW"));
    }
    if(IS("ReleaseSemaphore")){
        if(!a || !b || b>GET(a+8,4)-GET(a,4)) return 0;
        if(c) PUT(c,4,GET(a,4));
        PUT(a,4,GET(a,4)+b);return 1;
    }
    if(IS("WaitForMultipleObjects") || IS("WaitForMultipleObjectsEx") || IS("WaitForSingleObjectEx") || IS("WaitForSingleObject")){
        int multi=IS("WaitForMultipleObjects") || IS("WaitForMultipleObjectsEx"),all=multi && c;
        u32 count=multi?U(0):1,timeout=multi?U(3):U(1);
        if(!count || count>64) return BAD64;
        Worker *job=m->working?m->d.jobs+m->working-1:NULL;
        u64 deadline=timeout==INFINITE?BAD64:(u64)m->d.ms+timeout;
        if(job && job->deadline) deadline=job->deadline;
        if(job) job->deadline=0;
        for(;;){
            if(((IS("WaitForSingleObjectEx") && c) || (IS("WaitForMultipleObjectsEx") && A(4))) &&
               w_alert(m)) return WAIT_IO_COMPLETION;
            u32 j=0;
            for(;j<count;j++){
                int yes=w_ready(m,multi?GET(b+8ull*j,8):a,!all);
                if(!all && yes) return j;
                if(all && !yes) break;
            }
            if(all && j==count){
                for(j=0;j<count;j++) w_ready(m,GET(b+8ull*j,8),1);
                return 0;
            }
            if(m->d.ms>=deadline || m->stopped) return WAIT_TIMEOUT;
            if(job){job->deadline=deadline;m->yielded=3;return WAIT_TIMEOUT;}
            w_block(m);
        }
    }
    if(IS("DuplicateHandle")){
        if(!w_try_ptr(m,A(3),8,1)){PUT(s+48,4,87);return 0;}
        /* A duplicated pseudo handle must continue to identify its creator. */
        if(b==BAD64-1) b=m->working?m->d.jobs[m->working-1].handle:W_MAIN_THREAD;
        PUT(A(3),8,b);return 1;
    }
    if(IS("GetHandleInformation") && a && a!=BAD64){PUT(b,4,0);return 1;}
    if(IS("GlobalAlloc")) return w_alloc(m,b);
    if(IS("GlobalLock")) return a;
    if(IS("GlobalSize")) return a?GET(a-16,8):0;
    if(IS("GlobalMemoryStatusEx")){
        if(GET(a,4)!=64) return 0;
        u64 used=w_committed(m)+w_space_committed(m),total=m->vspace?PHYSICAL64:m->capacity;
        for(u32 i=8;i<40;i+=16){PUT(a+i,8,total);PUT(a+i+8,8,used<total?total-used:0);}
        total=m->vspace?w_space_size(m):m->capacity;
        PUT(a+40,8,total);PUT(a+48,8,total-(m->vspace?used:m->d.brk-ARENA64));
        return 1;
    }
    if(IS("GetTimeZoneInformation")){memset(M(a,172),0,172);return 0;}
    if(IS("GetLocaleInfoA")){
        u32 len=U(3);
        if(len>INT_MAX || len>m->capacity || (len && !c)) return 0;
        return (u32)GetLocaleInfoA(U(0),U(1),len?(char *)M(c,len):NULL,(int)len);
    }
    if(IS("SystemTimeToFileTime")) return (u32)SystemTimeToFileTime((SYSTEMTIME *)R(a,16),(FILETIME *)M(b,8));
    if(IS("GetShortPathNameW")){
        size_t n=wcslen(w_wide(m,a))+1;
        if(n>c) return n;
        memmove(M(b,n*2),R(a,n*2),n*2);return n-1;
    }
    if(IS("SHGetSpecialFolderPathW")){memcpy(M(b,8),L"G:\\",8);return 1;}
    if(IS("SetFilePointerEx")){
        FILE *f=w_file(m,a);
        if(!f || U(3)>2 || _fseeki64(f,(s64)b,(int)A(3))) return 0;
        if(c) PUT(c,8,_ftelli64(f));
        return 1;
    }
    if(IS("HidD_GetHidGuid")){
        static const u32 hid[]={0x4d1e55b2,0x11cff16f,0x1100cb88,0x30000011};
        memcpy(M(a,16),hid,16);return 0;
    }
    if(IS("SetupDiGetClassDevsW")) return BAD64;
    if(IS("SetupDiEnumDeviceInterfaces")){PUT(s+48,4,259);return 0;}
    return legacy(m,name);
}
