/* Additional AMD64 contracts for the offline desktop. Keep all guest memory
   accesses bounded and all filesystem requests in the existing G: sandbox. */
#include "w64.h"
#include <windows.h>
#include <objbase.h>
#include <direct.h>

static u64 unicode(Machine *m,const char *name)
{
    int len=(int)A(2);
    if(len< -1 || len>0x100000 || !A(1)) return 0;
    const wchar_t *in=len<0?w_wide(m,A(1)):(wchar_t *)R(A(1),2ull*(u32)len);
    if(IS("IsNormalizedString")) return (u32)IsNormalizedString((NORM_FORM)U(0),in,len);
    int cap=(int)A(4);
    if(cap<0 || cap>0x100000 || (cap && !A(3))) return 0;
    wchar_t *out=cap?(wchar_t *)M(A(3),2ull*(u32)cap):NULL;
    if(IS("NormalizeString")) return (u32)NormalizeString((NORM_FORM)U(0),in,len,out,cap);
    if(IS("IdnToAscii")) return (u32)IdnToAscii(U(0),in,len,out,cap);
    if(IS("IdnToUnicode")) return (u32)IdnToUnicode(U(0),in,len,out,cap);
    return (u32)IdnToNameprepUnicode(U(0),in,len,out,cap);
}

static u64 enumerate(Machine *m,const char *name)
{
    int ex=IS("FindFirstFileExA"),first=!IS("FindNextFileA");
    u64 a=A(0),out=ex?A(2):A(1),temp=0;
    if(!a || !out){PUT(m->d.scratch+48,4,87);return first?BAD64:0;}
    if(first){
        wchar_t path[260];
        int n=MultiByteToWideChar(1252,0,STR(a),-1,path,260);
        if(!n){PUT(m->d.scratch+48,4,123);return BAD64;}
        temp=w_copy(m,path,2ull*n);
        if(!temp){PUT(m->d.scratch+48,4,8);return BAD64;}
    }
    u64 buf=w_alloc(m,sizeof(WIN32_FIND_DATAW));
    if(!buf){w_free(m,temp);PUT(m->d.scratch+48,4,8);return first?BAD64:0;}
    u64 *dest=ex?&m->cpu.r8:&m->cpu.rdx;
    if(first) m->cpu.rcx=temp;
    *dest=buf;
    u64 result=w_files(m,ex?"FindFirstFileExW":first?"FindFirstFileW":"FindNextFileW");
    m->cpu.rcx=a;*dest=out;
    if(first?result!=BAD64:result!=0){
        const WIN32_FIND_DATAW *w=(const WIN32_FIND_DATAW *)R(buf,sizeof *w);
        WIN32_FIND_DATAA row={0};
        memcpy(&row,w,offsetof(WIN32_FIND_DATAA,cFileName));
        WideCharToMultiByte(1252,0,w->cFileName,-1,row.cFileName,260,NULL,NULL);
        WideCharToMultiByte(1252,0,w->cAlternateFileName,-1,row.cAlternateFileName,14,NULL,NULL);
        memcpy(M(out,sizeof row),&row,sizeof row);
    }
    w_free(m,buf);w_free(m,temp);return result;
}

static u64 topology(Machine *m)
{
    /* One package, one NUMA node, two physical cores, one group. Build
       variable-length native records locally before touching guest memory. */
    union { SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX row; u8 bytes[512]; } storage={0};
    DWORD request=U(0),used=0;
    static const DWORD kinds[]={RelationProcessorCore,RelationProcessorCore,
        RelationNumaNode,RelationProcessorPackage,RelationGroup};
    for(UINT i=0;i<5;i++){
        if(request!=RelationAll && request!=kinds[i]) continue;
        SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *row=(void *)(storage.bytes+used);
        row->Relationship=(LOGICAL_PROCESSOR_RELATIONSHIP)kinds[i];
        if(kinds[i]==RelationGroup){
            GROUP_RELATIONSHIP *g=&row->Group;
            g->MaximumGroupCount=g->ActiveGroupCount=1;
            g->GroupInfo[0].MaximumProcessorCount=g->GroupInfo[0].ActiveProcessorCount=2;
            g->GroupInfo[0].ActiveProcessorMask=3;
            row->Size=8+sizeof(*g);
        }else if(kinds[i]==RelationNumaNode){
            row->NumaNode.GroupCount=1;row->NumaNode.GroupMask.Mask=3;
            row->Size=8+sizeof(row->NumaNode);
        }else{
            row->Processor.GroupCount=1;
            row->Processor.GroupMask[0].Mask=i<2?1u<<i:3;
            row->Size=8+sizeof(row->Processor);
        }
        used+=row->Size;
    }
    if(!used || !A(2)){PUT(m->d.scratch+48,4,87);return 0;}
    u32 cap=(u32)GET(A(2),4);
    PUT(A(2),4,used);
    if(!A(1) || cap<used){PUT(m->d.scratch+48,4,122);return 0;}
    memcpy(M(A(1),used),storage.bytes,used);return 1;
}

static u64 once(Machine *m)
{
    u64 a=A(0),b=A(1),c=A(2),d=A(3),v=GET(a,8);
    if(!b || v==3) return 0;
    while(v==1 && !m->stopped){
        if(m->working){m->yielded=3;return 0;}
        w_block(m);v=GET(a,8);
    }
    if(!v){
        PUT(a,8,1);
        if(d) PUT(d,8,0);
        if(!w_call(m,b,a,c,d,0)){PUT(a,8,0);return 0;}
        v=d?GET(d,8):0;
        if(v&3){PUT(a,8,0);return 0;}
        PUT(a,8,v|2);return 1;
    }
    if((v&3)!=2) return 0;
    if(d) PUT(d,8,v&~3ull);
    return 1;
}

static u64 clock_text(Machine *m,const char *name)
{
    int cap=(int)A(5),n;
    if(cap<0 || cap>4096 || (cap && !A(4))){PUT(m->d.scratch+48,4,87);return 0;}
    const wchar_t *locale=A(0)?w_wide(m,A(0)):NULL,*format=A(3)?w_wide(m,A(3)):NULL;
    const SYSTEMTIME *when=(const SYSTEMTIME *)(A(2)?R(A(2),sizeof(SYSTEMTIME)):NULL);
    SYSTEMTIME now;
    if(!when){
        u64 t=133444736000000000ull+10000ull*m->d.ms;
        FILETIME ft;memcpy(&ft,&t,8);
        FileTimeToSystemTime(&ft,&now);when=&now;
    }
    wchar_t *out=cap?(wchar_t *)M(A(4),2ull*(u32)cap):NULL;
    n=IS("GetTimeFormatEx")?GetTimeFormatEx(locale,U(1),when,format,out,cap):
                            GetDateFormatEx(locale,U(1),when,format,out,cap,NULL);
    if(!n) PUT(m->d.scratch+48,4,GetLastError());
    return (u32)n;
}

u64 w_platform(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),d=A(3),err=m->d.scratch+48;
#ifdef W64_UCRT
    if(IS("_execute_onexit_table") || IS("__sys_nerr")) return uc_shared(name)(m,name);
#endif
    if(!strncmp(name,"IdnTo",5) || IS("NormalizeString") || IS("IsNormalizedString"))
        return unicode(m,name);
    if(IS("RtlVirtualUnwind") || IS("RtlLookupFunctionEntry")) return w_exception(m,name);
    if(IS("RtlPcToFileHeader")){
        const WModule *p=w_image(m,a);
        u64 base=p?m->base+p->offset:0;
        if(b) PUT(b,8,base);
        return base;
    }
    if(IS("RtlGetDeviceFamilyInfoEnum")){
        if(a) PUT(a,8,0);
        if(b) PUT(b,4,3);
        if(c) PUT(c,4,0);
        return 0;
    }
    if(IS("NtQueryInformationProcess") || IS("CallNtPowerInformation")) return 0xc0000002;
    if(!strncmp(name,"Fls",3)) return w_local(m,name);
    if(IS("InitOnceExecuteOnce")) return once(m);
    if(IS("RtlRunOnceExecuteOnce")) return once(m)?0:0xc0000001u;
    if(strstr(name,"ConditionVariable")) return w_threads(m,name);
    if(IS("WaitForMultipleObjectsEx")) return w_extra(m,name);
    if(IS("InterlockedFlushSList") || IS("InterlockedPopEntrySList")){
        u64 p=GET(a+8,8)&~15ull;
        if(p){
            int flush=IS("InterlockedFlushSList");
            PUT(a+8,8,flush?0:GET(p,8)|1);
            PUT(a,8,flush?0:GET(a,8)+65535);
        }
        return p;
    }
    if(IS("HeapQueryInformation") && !b){
        if(A(4)) PUT(A(4),8,4);
        if(c && d>=4){PUT(c,4,0);return 1;}
        return 0;
    }
    if(IS("IsThreadAFiber")) return 0;
    if(IS("SetThreadIdealProcessor")) return w_threads(m,name);
    if(IS("GetOverlappedResultEx") || IS("CancelIoEx")) return w_async(m,name);
    if(IS("GetProcessId")) return a==BAD64;
    if(IS("GetLogicalProcessorInformationEx")) return topology(m);
    if(IS("ReplaceFileW") || IS("CopyFileA")) return w_save_api(m,name);
    if(IS("GetActiveProcessorGroupCount")) return 1;
    if(IS("GetActiveProcessorCount")){
        if(!(u16)a || (u16)a==0xffff) return 2;
        PUT(err,4,87);return 0;
    }
    if(IS("GetSystemCpuSetInformation")){
        SYSTEM_CPU_SET_INFORMATION rows[2]={0};
        if(!c || U(4)){PUT(err,4,87);return 0;}
        PUT(c,4,sizeof rows);
        if(!a || U(1)<sizeof rows){PUT(err,4,122);return 0;}
        for(u8 i=0;i<2;i++){
            rows[i].Size=sizeof rows[i];
            rows[i].Type=CpuSetInformation;
            rows[i].CpuSet.Id=256u+i;
            rows[i].CpuSet.LogicalProcessorIndex=rows[i].CpuSet.CoreIndex=i;
        }
        memcpy(M(a,sizeof rows),rows,sizeof rows);return 1;
    }
    if(IS("GetThreadGroupAffinity") || IS("SetThreadSelectedCpuSets") || IS("SetThreadGroupAffinity")) return w_threads(m,name);
    if(IS("GetPhysicallyInstalledSystemMemory")){PUT(a,8,8ull<<20);return 1;}
    if(IS("GlobalMemoryStatus")){
        memset(M(a,64),0,64);PUT(a,4,64);PUT(a+4,4,50);
        for(u32 i=0;i<3;i++){PUT(a+8+16*i,8,8ull<<30);PUT(a+16+16*i,8,4ull<<30);}
        return 0;
    }
    if(IS("GetLocalTime")){
        u64 t=133444736000000000ull+10000ull*m->d.ms;
        FILETIME ft;memcpy(&ft,&t,8);
        FileTimeToSystemTime(&ft,(SYSTEMTIME *)M(a,16));return 0;
    }
    if(IS("GetUserDefaultLocaleName") || IS("GetSystemDefaultLocaleName")){
        if(!a || (s32)b<6){PUT(err,4,a?122:87);return 0;}
        memcpy(M(a,12),L"en-US",12);return 6;
    }
    if(IS("GetUserNameW") || IS("GetComputerNameW") || IS("GetComputerNameA")){
        u32 cap=(u32)GET(b,4);PUT(b,4,cap<7 || IS("GetUserNameW")?7:6);
        if(cap<7){PUT(err,4,122);return 0;}
        if(IS("GetComputerNameA")) memcpy(M(a,7),"Player",7);
        else memcpy(M(a,14),L"Player",14);
        return 1;
    }
    if(IS("LocalAlloc")) return w_alloc(m,b);
#ifdef W64_DEBUG_INFO
    if(IS("SymCleanup") || IS("SymGetModuleBase64")) return w_debug_info(m,name);
#endif
    if(IS("CoTaskMemAlloc")) return w_alloc(m,a);
    if(IS("StringFromGUID2") && c>=39) return (u32)StringFromGUID2((GUID *)R(a,16),(wchar_t *)M(b,78),39);
    if(IS("CoCreateGuid")){
        for(u32 i=0;i<4;i++) PUT(a+4*i,4,w_core(m,"rand"));
        PUT(a+7,1,(GET(a+7,1)&15)|64);PUT(a+8,1,(GET(a+8,1)&63)|128);return 0;
    }
    if(IS("lstrlenA")) return a?strlen(STR(a)):0;
    if(IS("lstrcmpA")) return (u32)strcmp(STR(a),STR(b));
    if(IS("strspn")) return strspn(STR(a),STR(b));
    if(IS("__sys_nerr")) return m->d.scratch+104;
    if(IS("PathFileExistsA") || IS("_access")){
        int found=w_storage(m,"GetFileAttributesA")!=BAD64;
        return IS("_access")?(found?0:BAD64):(u64)found;
    }
    if(IS("PathRemoveFileSpecA")){
        char *text=STR(a),*last=strrchr(text,'\\');
        if(!last || !last[1]) return 0;
        PUT(a+(size_t)(last-text)+(last==text+2 && text[1]==':'),1,0);return 1;
    }
    if(IS("FindFirstFileA") || IS("FindFirstFileExA") || IS("FindNextFileA")) return enumerate(m,name);
    if(IS("CreateFile2")){
        u64 saved=GET(m->cpu.rsp+40,8);
        u64 flags=GET(m->cpu.rsp+48,8);
        PUT(m->cpu.rsp+48,8,saved?GET(saved+8,4):0);
        PUT(m->cpu.rsp+40,8,d);
        u64 h=w_files(m,"CreateFileW");
        PUT(m->cpu.rsp+48,8,flags);PUT(m->cpu.rsp+40,8,saved);return h;
    }
    if(IS("SHGetFolderPathA")) return w_folder(m,name);
    if(IS("GetSystemDirectoryW")){
        static const wchar_t dir[]=L"G:\\Windows\\System32"; /* The guest has one drive. */
        if(!a || U(1)<sizeof dir/2) return sizeof dir/2;
        memcpy(M(a,sizeof dir),dir,sizeof dir);return sizeof dir/2-1;
    }
    if(!strncmp(name,"SetCurrentDirectory",19)) return w_storage(m,name);
    if(IS("GetTimeFormatEx") || IS("GetDateFormatEx")) return clock_text(m,name);
    if(IS("SHFileOperationA")) return 5;
    if(IS("SHCreateDirectoryExA")){
        m->cpu.rcx=b;
        return w_delta(m,"CreateDirectoryA")?0:GET(m->d.scratch+48,4);
    }
    if(IS("SHCreateDirectoryExW") || IS("CreateDirectoryExW")){
        wchar_t path[260];
        int ok=w_path(m,b,1,path) && !_wmkdir(path);
        return IS("SHCreateDirectoryExW")?(ok?0:183):(u64)ok;
    }
    if(IS("GetScaleFactorForMonitor")){PUT(b,4,100);return 0;}
    if(IS("PeekMessageA") || IS("DispatchMessageA") || IS("PostMessageA") || IS("SendMessageA") ||
       IS("AdjustWindowRect") || IS("RegisterClassA")) return w_messages(m,name);
    if(IS("GetKeyboardLayoutNameA")){memcpy(M(a,9),"00000409",9);return 1;}
    if(IS("UpdateWindow") || IS("InvalidateRect")) return w_windows(m,name);
    if(IS("ShowCursor") || IS("GetWindowLongPtrA") || IS("SetWindowLongPtrA") ||
       IS("SetWindowTextA") || IS("GetWindowTextA") || IS("GetWindowTextLengthA")) return w_windows(m,name);
    if(IS("LoadCursorA") || IS("IsProcessDPIAware") || IS("SetProcessDPIAware")) return 1;
    if(IS("DialogBoxParamA")) return BAD64;
    if(IS("timeGetDevCaps") && b>=8){PUT(a,4,1);PUT(a+4,4,1000);return 0;}
    if(IS("timeKillEvent") || IS("timeGetDevCaps")) return 97;
    /* Absent optional facilities, including timers, process control and symbol servers. */
    PUT(err,4,ERROR_CALL_NOT_IMPLEMENTED);return 0;
}
