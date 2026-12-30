#include "w64.h"
#include <windows.h>
#include <shellapi.h>
#include <ctype.h>
#include <math.h>

void w_args(Machine *m,const wchar_t *line)
{
    int count=0;
    wchar_t **argv=CommandLineToArgvW(line,&count);
    if(!argv || count<=0) abort();
    m->d.wcmd=w_copy(m,line,2*(wcslen(line)+1));
    m->d.argc=(u32)count;
    m->d.argv=w_alloc(m,8ull*(count+1));
    m->d.wargv=w_alloc(m,8ull*(count+1));
    for(int i=-1;i<count;i++){
        const wchar_t *s=i<0?line:argv[i];
        int n=WideCharToMultiByte(CP_UTF8,0,s,-1,NULL,0,NULL,NULL);
        u64 str=w_alloc(m,(u64)n);
        WideCharToMultiByte(CP_UTF8,0,s,-1,(char *)M(str,n),n,NULL,NULL);
        if(i<0) m->d.cmd=str;
        else {
            PUT(m->d.argv+8ull*i,8,str);
            PUT(m->d.wargv+8ull*i,8,w_copy(m,s,2*(wcslen(s)+1)));
        }
    }
    /* A process starts in its program's folder, as a shell or launcher runs it. */
    const wchar_t *leaf=wcsrchr(argv[0],'\\');
    if(leaf && leaf-argv[0]>3){
        u64 dir=w_copy(m,argv[0],2*(u64)(leaf-argv[0])+2);
        PUT(dir+2*(u64)(leaf-argv[0]),2,0);PUT(m->d.scratch+56,8,dir);
    }
    LocalFree(argv);
    u64 a=m->d.scratch;
    PUT(a,4,count);PUT(a+8,8,m->d.argv);PUT(a+16,8,m->d.cmd);
    PUT(a+24,8,a+128);
    m->d.locale=w_alloc(m,128);
    PUT(m->d.locale,8,w_copy(m,".",2));
    for(int i=1;i<10;i++) PUT(m->d.locale+8ull*i,8,a+128);
}

static u64 crt_string(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),n=A(2);
    if(IS("strlen") || IS("SDL_strlen")) return strlen(STR(a));
    if(IS("wcslen") || IS("SDL_wcslen")) return wcslen(w_wide(m,a));
    if(IS("memcpy") || IS("memmove") || IS("SDL_memcpy")){
        if(n) memmove(M(a,n),R(b,n),n);
        return a;
    }
    if(IS("memset")){if(n) memset(M(a,n),(int)b,n);return a;}
    if(IS("memcmp")) return n?(u32)memcmp(R(a,n),R(b,n),n):0;
    if(IS("strcmp")) return (u32)strcmp(STR(a),STR(b));
    if(IS("strncmp") || IS("_strnicmp")){
        /* Bounded ranges such as archive signatures need no terminator. */
        int fold=IS("_strnicmp");
        for(u64 i=0;i<n;i++){
            int x=(u8)GET(a+i,1),y=(u8)GET(b+i,1);
            if(fold){x=tolower(x);y=tolower(y);}
            if(x!=y || !x) return (u32)(x-y);
        }
        return 0;
    }
    if(IS("_stricmp")) return (u32)_stricmp(STR(a),STR(b));
    if(IS("strncpy")){
        if(!n) return a;
        u8 *dst=M(a,n);
        u64 i=0;
        while(i<n){
            u8 ch=(u8)GET(b+i,1);
            dst[i++]=ch;
            if(!ch) break;
        }
        memset(dst+i,0,n-i);
        return a;
    }
    if(IS("_strdup")) return w_copy(m,STR(a),strlen(STR(a))+1);
    if(IS("strchr") || IS("strrchr") || IS("strstr")){
        char *s=STR(a),*t=IS("strchr")?strchr(s,(int)b):IS("strrchr")?strrchr(s,(int)b):strstr(s,STR(b));
        return t?a+(u64)(t-s):0;
    }
    if(IS("atoi")) return (u32)atoi(STR(a));
    if(IS("atof")){double f=atof(STR(a));memcpy(&m->cpu.ymm[0],&f,8);return 0;}
    if(IS("sqrtf")){
        float f;memcpy(&f,&m->cpu.ymm[0],4);f=sqrtf(f);memcpy(&m->cpu.ymm[0],&f,4);return 0;
    }
    if(IS("tolower")) return (u32)tolower((u8)a);
    if(IS("toupper")) return (u32)toupper((u8)a);
    if(IS("isalpha")) return (u32)isalpha((u8)a);
    if(IS("isprint")) return (u32)isprint((u8)a);
    if(IS("isspace")) return (u32)isspace((u8)a);
    if(IS("isxdigit")) return (u32)isxdigit((u8)a);
    return w_files(m,name);
}

/* Resolve pseudo-code pages against the guest locale. Lengths are in
   source/destination code units, and only -1 includes a trailing NUL. */
static u64 convert_text(Machine *m,int wide_out)
{
    UINT cp=U(0),flags=U(1);
    int n=(int)U(3),cap=(int)U(5),result;
    u64 src=A(2),dest=A(4),err=m->d.scratch+48;
    if(cp==CP_ACP || cp==CP_THREAD_ACP) cp=1252;
    if(cp==CP_OEMCP) cp=437;
    if(!src || !n || n< -1 || cap<0 || (cap && (!dest || src==dest))) goto invalid;
    void *out=cap?w_try_ptr(m,dest,(u64)cap*(wide_out?2:1),1):NULL;
    if(cap && !out) goto invalid;
    if(wide_out){
        const char *in=n<0?STR(src):(const char *)w_try_ptr(m,src,(u32)n,0);
        if(!in) goto invalid;
        result=MultiByteToWideChar(cp,flags,in,n,out,cap);
    }else{
        const wchar_t *in=n<0?w_wide(m,src):(const wchar_t *)w_try_ptr(m,src,2ull*(u32)n,0);
        char replacement[2]={0};
        BOOL used=FALSE;
        u64 fallback=A(6),report=A(7);
        if(!in || ((cp==CP_UTF8 || cp==CP_UTF7) && (fallback || report))) goto invalid;
        if(report && !w_try_ptr(m,report,4,1)) goto invalid;
        if(fallback){
            if(!w_try_ptr(m,fallback,1,0)) goto invalid;
            replacement[0]=(char)GET(fallback,1);
            if(IsDBCSLeadByteEx(cp,(BYTE)replacement[0])){
                if(!w_try_ptr(m,fallback+1,1,0)) goto invalid;
                replacement[1]=(char)GET(fallback+1,1);
            }
        }
        result=WideCharToMultiByte(cp,flags,in,n,out,cap,fallback?replacement:NULL,report?&used:NULL);
        if(result && report) PUT(report,4,used);
    }
    if(!result){DWORD error=GetLastError();PUT(err,4,error);}
    return (u32)result;
invalid:
    PUT(err,4,ERROR_INVALID_PARAMETER);return 0;
}

u64 w_core(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),n=A(2),s=m->d.scratch;
#ifdef W64_UCRT
    Service handler=uc_shared(name);
    if(handler) return handler(m,name);
#endif
#ifdef W64_WINRT
    if(IS("CoInitializeEx") || IS("CoUninitialize")) return w_winrt(m,name);
#endif
#ifdef W64_DEBUG_INFO
    if(IS("SymInitialize") || IS("SymSetOptions") || IS("SetupDiDestroyDeviceInfoList")) return w_debug_info(m,name);
#endif
    if(IS("EnumDisplayMonitors") || strstr(name,"Cursor")) return w_windows(m,name);
    if(strstr(name,"AffinityMask") || IS("GetCurrentProcessorNumber")) return w_threads(m,name);
    if(strstr(name,"Completion") || strstr(name,"WaitableTimer") ||
       IS("GetLogicalProcessorInformation") || IS("GetOverlappedResult")) return w_async(m,name);
#ifdef W64_DIALOGS
    if(IS("DestroyIcon")) return w_dialogs(m,name);
#endif
#ifdef W64_TOKEN_SERVICES
    if(IS("OpenProcessToken") || (IS("CloseHandle") && (a>>24)==0x61)) return w_identity(m,name);
#endif
#ifdef W64_PROCESS_INFO
    if(IS("CreateToolhelp32Snapshot") && (U(0)&8)) return w_process_info(m,name);
    if(IS("GetConsoleScreenBufferInfo") || IS("GetNumberOfConsoleInputEvents") ||
       IS("ReadConsoleInputA") || (IS("CloseHandle") && (a>>24)>=0x62 && (a>>24)<=0x64)) return w_process_info(m,name);
#endif
    if((IS("CreateToolhelp32Snapshot") && (U(0)&4)) ||
       (IS("CloseHandle") && (a>>24)==0x65)) return w_thread_list(m,name);
    if(IS("OpenThread") || IS("GetThreadContext") || IS("SetThreadContext")) return w_threads(m,name);
    if(IS("FatalAppExitA")){m->stopped=1;m->status=3;return 0;}
    if(IS("MoveFileA")){
        m->cpu.r8=0;
        u64 ok=w_save_api(m,"MoveFileExA");
        m->cpu.r8=n;return ok;
    }
    if(IS("LocalFileTimeToFileTime")){
        if(!w_try_ptr(m,a,8,0) || !w_try_ptr(m,b,8,1)){PUT(s+48,4,87);return 0;}
        PUT(b,8,GET(a,8));return 1; /* Guest local time is UTC. */
    }
    if(IS("RtlGetVersion")) return w_startup(m,"GetVersionExW")?0:0xc000000du;
    if(IS("malloc")) return w_alloc(m,a);
    if(IS("HeapAlloc")) return w_heap_alloc(m,n);
    if(IS("calloc")) return b && a>m->capacity/b?0:w_alloc(m,a*b);
    if(IS("free") || IS("SDL_free")){w_free(m,a);return 0;}
    if(IS("HeapFree")){w_free(m,n);return 1;}
    if(IS("realloc")){
        if(a && b) return w_resize(m,a,b);
        w_free(m,a);
        return b?w_alloc(m,b):0;
    }
    if(IS("GetCommandLineW")) return m->d.wcmd;
    if(IS("CommandLineToArgvW")){PUT(b,4,m->d.argc);return m->d.wargv;}
    if(IS("__p___argc")) return s;
    if(IS("__p___argv")) return s+8;
    if(IS("__p__acmdln")) return s+16;
    if(IS("__p__environ")) return s+24;
    if(IS("_errno")) return s+32;
    if(IS("__p__commode")) return s+36;
    if(IS("__p__fmode")) return s+40;
    if(IS("localeconv")) return m->d.locale;
    if(IS("_initterm") || IS("_initterm_e")){
        for(;a<b && !m->stopped;a+=8){
            u64 fn=GET(a,8);
            if(fn && w_call(m,fn,0,0,0,0) && IS("_initterm_e")) return 1;
        }
        return 0;
    }
    if(IS("exit") || IS("_exit") || IS("TerminateProcess") || IS("abort") || IS("_assert")){
        m->stopped=1;m->status=IS("TerminateProcess")?(int)b:IS("abort")||IS("_assert")?3:(int)a;
        return 0;
    }
    if(IS("MonitorFromWindow")) return w_windows(m,name);
    if(IS("GetProcessHeap")) return 1;
    if(IS("LocalFree")){if(a!=m->d.wargv) w_free(m,a);return 0;}
    if(IS("GetEnvironmentVariableA") || IS("GetEnvironmentVariableW") || IS("IsProcessorFeaturePresent") ||
       IS("GetVersionExA") || IS("GetVersionExW") || IS("FormatMessageA") || IS("FormatMessageW"))
        return w_startup(m,name);
    if(IS("GetLocaleInfoA")){
        if(U(3)>65536) return 0;
        return (u32)GetLocaleInfoA(U(0),U(1),U(3)?(char *)M(n,U(3)):NULL,(int)A(3));
    }
    if(strstr(name,"SRWLock") || strstr(name,"CriticalSection") || IS("SetThreadPriority") ||
       IS("GetThreadPriority") || IS("ResumeThread") || IS("SuspendThread")) return w_threads(m,name);
    if(IS("GetCurrentProcess")) return BAD64;
    if(IS("GetModuleHandleW") || IS("LoadLibraryW")){
        if(!a) return IS("GetModuleHandleW")?m->base:0;
        return w_module_w(m,a);
    }
    if(IS("GetStartupInfoA")){memset(M(a,104),0,104);PUT(a,4,104);return 0;}
    if(!strncmp(name,"Virtual",7)) return w_virtual(m,name);
    if(IS("GetLastError")) return (u32)GET(s+48,4);
    if(!strncmp(name,"Reg",3) && strncmp(name,"Register",8)) return w_registry(m,name);
    if(IS("ReplaceFileA") || IS("MoveFileExA") || IS("MoveFileExW") ||
       IS("GetVolumeInformationA") || IS("GetVolumeInformationW") || IS("GetDiskFreeSpaceExA"))
        return w_save_api(m,name);
    if(IS("CreateThread") || IS("_beginthreadex")){
        u64 h=n?w_spawn(m,n,A(3)):0;
        if(!h){PUT(s+48,4,ERROR_NOT_ENOUGH_MEMORY);return 0;}
        for(u32 i=0;i<WORKERS64;i++) if(m->d.jobs[i].handle==h){
            m->d.jobs[i].suspended=!!(U(4)&CREATE_SUSPENDED);
            if(A(5)) PUT(A(5),4,i+2);
        }
        return h;
    }
    if(IS("_endthreadex") && m->working){m->yielded=2;return U(0);}
    if(IS("Sleep")){w_delay(m,U(0));return 0;}
    if(IS("CreateEventA")){u64 e=w_alloc(m,8); PUT(e,4,n);PUT(e+4,4,b);return w_named(m,e,A(3),1,0);}
    if(IS("SetEvent") || IS("ResetEvent")){PUT(a,4,IS("SetEvent"));return 1;}
    /* Offline replay stream only. Never use this for host keys or secrets. */
    if(IS("CryptAcquireContextA")){if(!a) return 0;PUT(a,8,0x57435259);return 1;}
    if(IS("CryptReleaseContext")) return a==0x57435259;
    if(IS("CryptGenRandom") || IS("BCryptGenRandom") || IS("SystemFunction036")){
        /* SystemFunction036 is RtlGenRandom, the source of the UCRT's rand_s. */
        int bcrypt=IS("BCryptGenRandom"),plain=IS("SystemFunction036");
        u64 out=bcrypt?b:plain?a:n;
        u32 count=bcrypt?U(2):U(1);
        if((count && !out) || (!bcrypt && !plain && a!=0x57435259)) return bcrypt?0xc000000d:0;
        if(count){
            u8 *dst=M(out,count);
            for(u32 i=0;i<count;i++){
                m->d.entropy=m->d.entropy*1664525u+1013904223u;
                dst[i]=(u8)(m->d.entropy>>24);
            }
        }
        return !bcrypt;
    }
    if(IS("srand")){m->d.random=(u32)a;return 0;}
    if(IS("rand") || IS("rand_s")){
        m->d.random=m->d.random*214013+2531011;
        if(IS("rand_s")){PUT(a,4,m->d.random);return 0;}
        return (m->d.random>>16)&32767;
    }
    if(IS("_time64")){u64 v=1700000000+m->d.ms/1000;if(a) PUT(a,8,v);return v;}
    if(IS("MultiByteToWideChar") || IS("WideCharToMultiByte"))
        return convert_text(m,IS("MultiByteToWideChar"));
    return crt_string(m,name);
}
