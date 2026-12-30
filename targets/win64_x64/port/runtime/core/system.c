/* Guest CRT startup, cooperative synchronization and offline system probes. */
#include "extensions.h"
#include <windows.h>

static u64 locale_api(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),d=A(3);
    if(IS("GetACP") || IS("GetConsoleOutputCP")) return 1252;
    if(IS("GetOEMCP")) return 437;
    if(IS("GetUserDefaultLCID")) return 0x409;
    if(IS("IsValidCodePage")) return (u32)IsValidCodePage(U(0));
    if(IS("IsValidLocale")) return (u32)IsValidLocale(U(0),U(1));
    if(IS("GetCPInfo")){
        UINT cp=U(0);
        if(cp==CP_ACP || cp==CP_THREAD_ACP) cp=1252;
        if(cp==CP_OEMCP) cp=437;
        if(!b){PUT(m->d.scratch+48,4,87);return 0;}
        if(GetCPInfo(cp,(CPINFO *)M(b,sizeof(CPINFO)))) return 1;
        DWORD err=GetLastError();PUT(m->d.scratch+48,4,err);return 0;
    }
    if(IS("GetStringTypeW")){
        int n=(int)c;
        if(n<0 && n!=-1) return 0;
        u64 len=n==-1?wcslen(w_wide(m,b))+1:c;
        return (u32)GetStringTypeW(U(0),(wchar_t *)R(b,2*len),n,(WORD *)M(d,2*len));
    }
    if(IS("GetLocaleInfoW") || IS("GetLocaleInfoEx")){
        if(U(3)>65536) return 0;
        wchar_t *dest=d?(wchar_t *)M(c,2*U(3)):NULL;
        if(IS("GetLocaleInfoEx")) return (u32)GetLocaleInfoEx(a?w_wide(m,a):L"en-US",U(1),dest,(int)d);
        return (u32)GetLocaleInfoW(U(0),U(1),dest,(int)d);
    }
    if(IS("LCMapStringW") || IS("LCMapStringEx")){
        int n=(int)d,cap=(int)A(5);
        if(!c || !n || n< -1 || cap<0 || cap>0x1000000 || (cap && !A(4))){
            PUT(m->d.scratch+48,4,87);return 0;
        }
        wchar_t *src=n==-1?w_wide(m,c):(wchar_t *)R(c,2ull*(u32)n);
        u64 bytes=(U(1)&LCMAP_SORTKEY)?(u32)cap:2ull*(u32)cap;
        wchar_t *dest=cap?(wchar_t *)M(A(4),bytes):NULL;
        int result=IS("LCMapStringEx")?LCMapStringEx(a?w_wide(m,a):L"en-US",U(1),src,n,dest,cap,NULL,NULL,0):
            LCMapStringW(U(0),U(1),src,n,dest,cap);
        if(!result) PUT(m->d.scratch+48,4,GetLastError());
        return (u32)result;
    }
    if(IS("CompareStringW") || IS("CompareStringEx") || IS("CompareStringA")){
        int x=(int)d,y=(int)A(5);
        u64 e=A(4);
        if(!c || !e){PUT(m->d.scratch+48,4,87);return 0;}
        int result;
        if(IS("CompareStringA"))
            result=CompareStringA(U(0),U(1),x<0?STR(c):(char *)R(c,(u32)x),x,
                                  y<0?STR(e):(char *)R(e,(u32)y),y);
        else{
            wchar_t *s=x<0?w_wide(m,c):(wchar_t *)R(c,2ull*(u32)x);
            wchar_t *t=y<0?w_wide(m,e):(wchar_t *)R(e,2ull*(u32)y);
            result=IS("CompareStringEx")?CompareStringEx(a?w_wide(m,a):L"en-US",U(1),s,x,t,y,NULL,NULL,0):
                CompareStringW(U(0),U(1),s,x,t,y);
        }
        if(!result){DWORD err=GetLastError();PUT(m->d.scratch+48,4,err);}
        return (u32)result;
    }
    PUT(m->d.scratch+48,4,ERROR_CALL_NOT_IMPLEMENTED);
    return 0;
}

/* Console text goes to the run's own output. A long write is taken in parts,
   as the return count already allows. */
static u64 write_console(Machine *m)
{
    FILE *f=w_file(m,A(0));
    u32 n=min(U(2),8192u);
    if(!f || f==stdin || (n && !A(1))) return failed(m,f && f!=stdin?87:6);
    if(n){
        const wchar_t *s=(const wchar_t *)R(A(1),2ull*n);
        char text[3*8192];
        if(n>1 && n<U(2) && IS_HIGH_SURROGATE(s[n-1])) n--;
        int len=WideCharToMultiByte(CP_UTF8,0,s,(int)n,text,sizeof text,NULL,NULL);
        if(fwrite(text,1,(size_t)len,f)!=(size_t)len) return failed(m,ERROR_GEN_FAILURE);
        fflush(f);
    }
    if(A(3)) PUT(A(3),4,n);
    return 1;
}

u64 w_winapi(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),d=A(3);
    if(IS("lstrcatW")){
        if(!a || !b) return 0;
        size_t offset=2*wcslen(w_wide(m,a)),bytes=2*(wcslen(w_wide(m,b))+1);
        memmove(M(a+offset,bytes),R(b,bytes),bytes);return a;
    }
    /* No shell image cache or host file access in the virtual desktop. */
    if(IS("ExtractIconExW")) return 0;
    if(IS("ExitProcess") || IS("ExitThread") || IS("FreeLibraryAndExitThread")){
        u32 result=IS("FreeLibraryAndExitThread")?U(1):U(0);
        if(m->working && !IS("ExitProcess")) m->yielded=2;
        else{w_notify(m,0);m->stopped=1;m->status=(int)result;}
        return result;
    }
    if(IS("EncodePointer") || IS("DecodePointer")) return a^0x61f0dcec43000000ull;
    if(IS("GetCommandLineA")) return m->d.cmd;
    if(IS("shlwapi#12")) return w_stream(m,a,U(1));
    if(IS("GetEnvironmentStringsW") || IS("SetEnvironmentVariableA") || IS("SetEnvironmentVariableW") ||
       IS("VerifyVersionInfoA") || IS("VerifyVersionInfoW") || IS("VerSetConditionMask") ||
       IS("K32GetProcessMemoryInfo")) return w_startup(m,name);
    if(IS("GetFinalPathNameByHandleW") || IS("SetFileInformationByHandle")) return w_handle_info(m,name);
    if(IS("GlobalFree") || IS("FreeEnvironmentStringsW")){
        w_free(m,a);return IS("FreeEnvironmentStringsW");
    }
    if(IS("GetCurrentDirectoryW")) return w_storage(m,name);
    if(IS("GetModuleFileNameA")) return w_module_filename(m,0);
    if(IS("Thread32First") || IS("Thread32Next")) return w_thread_list(m,name);
    if(IS("GetSystemDirectoryA")){
        static const char dir[]="G:\\Windows\\System32"; /* The guest has one drive. */
        if(U(1)<sizeof dir) return sizeof dir;
        memcpy(M(a,sizeof dir),dir,sizeof dir);return sizeof dir-1;
    }
    if(IS("GetDriveTypeW")) return DRIVE_FIXED;
    if(IS("GetLogicalDrives")) return 1u<<6;
    if(IS("GetNativeSystemInfo")) return w_core(m,"GetSystemInfo");
    if(IS("LoadLibraryExW")) return w_core(m,"LoadLibraryW");
    if(IS("GetSystemTimePreciseAsFileTime")) return w_core(m,"GetSystemTimeAsFileTime");
    if(IS("GetTickCount64")) return m->d.ms++;
    if(IS("IsWow64Process")){PUT(b,4,0);return 1;}
    if(IS("GetExitCodeThread")){
        if(!w_try_ptr(m,b,4,1)){PUT(m->d.scratch+48,4,87);return 0;}
        if(a==BAD64-1 || a==W_MAIN_THREAD){PUT(b,4,STILL_ACTIVE);return 1;}
        if(!w_try_ptr(m,a,12,0)){PUT(m->d.scratch+48,4,6);return 0;}
        PUT(b,4,GET(a,4)?GET(a+8,4):STILL_ACTIVE);return 1;
    }
    if(IS("RtlPcToFileHeader")){
        const WModule *p=w_image(m,a);
        u64 base=p?m->base+p->offset:0;
        PUT(b,8,base);return base;
    }
    if(IS("RtlUnwind")) return w_exception(m,name);
    if(IS("FileTimeToSystemTime"))
        return (u32)FileTimeToSystemTime((FILETIME *)R(a,8),(SYSTEMTIME *)M(b,16));
    if(IS("SystemTimeToTzSpecificLocalTime") && !a){memmove(M(c,16),R(b,16),16);return 1;}
    if(IS("GetFileInformationByHandleEx") || IS("GetFileTime")) return w_file_info(m,name);
    if(IS("CopyFileW") || IS("CopyFileExW") || IS("GetDiskFreeSpaceExW")) return w_save_api(m,name);
    if(IS("SetFileAttributesW")){
        wchar_t path[260];
        if(!w_path(m,a,1,path)) return 0;
        return (u32)SetFileAttributesW(path,U(1)&(FILE_ATTRIBUTE_READONLY|FILE_ATTRIBUTE_NORMAL|FILE_ATTRIBUTE_ARCHIVE));
    }
    if(IS("GetFileType")) return w_file(m,a)?(a<m->d.streams+96?FILE_TYPE_CHAR:FILE_TYPE_DISK):0;
    if(IS("FindFirstFileExW")) return w_files(m,name);
    if(IS("SleepEx")){
        if(b && w_alert(m)) return WAIT_IO_COMPLETION;
        w_delay(m,U(0));return b && w_alert(m)?WAIT_IO_COMPLETION:0;
    }
    if(strstr(name,"SRWLock") || strstr(name,"ConditionVariable") || strstr(name,"Address") ||
       IS("InitializeCriticalSectionEx") || IS("SetThreadDescription") || IS("GetThreadDescription")) return w_threads(m,name);
    if(IS("InitOnceBeginInitialize")){
        if(!a || !c || U(1)>2){PUT(m->d.scratch+48,4,87);return 0;}
        u64 state=GET(a,8);
        while(state==1 && !U(1) && !m->stopped){
            if(m->working){m->yielded=3;return 0;}
            w_block(m);state=GET(a,8);
        }
        int ready=(state&3)==2;
        if(!ready && (U(1)==1 || state==1 || (state==3 && U(1)!=2))){
            PUT(m->d.scratch+48,4,ERROR_GEN_FAILURE);return 0;
        }
        if(!state) PUT(a,8,U(1)==2?3:1);
        PUT(c,4,!ready);
        if(d) PUT(d,8,ready?state&~3ull:0);
        return 1;
    }
    if(IS("InitOnceComplete")){
        if(!a || (U(1)!=0 && U(1)!=2 && U(1)!=4) || GET(a,8)!=(U(1)==2?3u:1u) ||
           (c&3) || (U(1)==4 && c)){PUT(m->d.scratch+48,4,87);return 0;}
        PUT(a,8,U(1)==4?0:c|2);return 1;
    }
    if(IS("QueueUserWorkItem")){
        if(!a || !w_lookup_code(m->p,a-m->base+m->p->base,0)){
            PUT(m->d.scratch+48,4,ERROR_INVALID_PARAMETER);return 0;
        }
        if(!w_submit(m,BAD64,a,b)){PUT(m->d.scratch+48,4,ERROR_NOT_ENOUGH_MEMORY);return 0;}
        return 1;
    }
    if(IS("CreateThreadpoolWork") && a){
        /* A creator reference plus one per outstanding cooperative worker. */
        u64 work=w_alloc(m,24);
        if(work){PUT(work,8,a);PUT(work+8,8,b);PUT(work+16,8,1);}
        return work;
    }
    if(IS("SubmitThreadpoolWork")){
        if(!w_submit(m,a,GET(a,8),GET(a+8,8))) PUT(m->d.scratch+48,4,ERROR_NOT_ENOUGH_MEMORY);
        return 0;
    }
    if(IS("WaitForThreadpoolWorkCallbacks")){
        if(b) w_pending(m,a);
        if(b) for(int i=0;i<WORKERS64;i++){
            Worker *job=m->d.jobs+i;
            if(job->work==a && !job->attached)
                memset(job->regs+offsetof(X64Cpu,rip),0,8);
        }
        while(!m->stopped && GET(a+16,8)>1){
            if(m->working){m->yielded=3;return 0;}
            w_block(m);
        }
        return 0;
    }
    if(IS("CloseThreadpoolWork")){
        PUT(a+16,8,GET(a+16,8)-1);
        if(!GET(a+16,8)) w_free(m,a);
        return 0;
    }
    if(IS("InterlockedPushEntrySList")){
        u64 head=GET(a+8,8)&~15ull;
        PUT(b,8,head);PUT(a+8,8,b|1);PUT(a,8,GET(a,8)+65537);return head;
    }
    if(IS("MulDiv")) return (u32)MulDiv((int)a,(int)b,(int)c);
    if(IS("SHGetFolderPathW")) return w_folder(m,name);
    if(IS("GetUserNameA")){
        u32 cap=(u32)GET(b,4);PUT(b,4,7);
        if(cap<7) return 0;
        memcpy(M(a,7),"Player",7);return 1;
    }
    if(IS("oleaut32#2")){
        if(!a) return 0;
        size_t bytes=2*wcslen(w_wide(m,a));
        u64 raw=w_alloc(m,bytes+6);
        if(!raw) return 0;
        PUT(raw,4,bytes);memcpy(M(raw+4,bytes+2),R(a,bytes+2),bytes+2);
        return raw+4;
    }
    if(IS("oleaut32#6")){if(a) w_free(m,a-4);return 0;}
    if(IS("oleaut32#8")){memset(M(a,24),0,24);return 0;}
    if(IS("oleaut32#9")){
#ifdef W64_AUTOMATION
        return w_automation(m,"VariantClear");
#else
        if(!a) return 0x80070057;
        u32 vt=(u32)GET(a,2);
        if(vt==8 && GET(a+8,8)) w_free(m,GET(a+8,8)-4);
        else if((vt&0x2000) && !(vt&0x4000)) return 0x80004001;
        memset(M(a,24),0,24);return 0;
#endif
    }
#ifdef W64_CALENDAR
    if(IS("GetDateFormatW") || IS("GetTimeFormatW")) return w_calendar(m,name);
#endif
#ifdef W64_PROCESS_INFO
    if(IS("SetErrorMode") || IS("GetConsoleMode") || IS("SetConsoleMode") ||
       IS("SetConsoleScreenBufferSize")) return w_process_info(m,name);
#endif
#ifdef W64_PROVIDERS
    if(IS("CertCloseStore") || IS("CertEnumCertificatesInStore")) return w_providers(m,name);
#endif
#ifdef W64_WINRT
    if(IS("OleInitialize") || IS("OleUninitialize")) return w_winrt(m,name);
#endif
    if(IS("OleInitialize") || IS("OleUninitialize") || IS("CoInitializeSecurity")) return 0;
    if(IS("CoSetProxyBlanket") || IS("RegisterDragDrop") || IS("RevokeDragDrop")) return 0x80004001;
    if(IS("WinVerifyTrust")) return 0x800b0004; /* no host trust provider */
    if(IS("SetupDiGetClassDevsA") || IS("FindFirstChangeNotificationW") ||
       IS("CreateConsoleScreenBuffer")) return BAD64;
    if(!strncmp(name,"CM_",3)) return 13;
    if(IS("WriteConsoleW")) return write_console(m);
    if(IS("SetupDiEnumDeviceInfo")){PUT(m->d.scratch+48,4,259);return 0;}
    /* No external process, shell, certificate, registry or console side effects. */
    return locale_api(m,name);
}
