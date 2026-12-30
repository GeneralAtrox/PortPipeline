/* Included by the standalone D3D11 guest. This PE is translated, never
   passed to the Windows loader. All callbacks are translated guest code. */
#include <shlobj.h>
#include <bcrypt.h>
#include <wincrypt.h>
static SRWLOCK lock;
static CONDITION_VARIABLE cv;
static INIT_ONCE once;
static DWORD tls,fls,worker_id;
static volatile DWORD ready,initialized,destroyed;
static volatile UINT messages;
#include "w64_endpoint.h"
static const GUID roaming={0x3eb685db,0x65f9,0x4cf6,{0xa0,0x3a,0xe3,0xef,0x65,0x72,0x9f,0x3d}};
__declspec(dllexport) BOOL CALLBACK init(PINIT_ONCE obj,void *arg,void **out)
{
    if(obj!=&once) return FALSE;
    *out=arg;initialized++;return TRUE;
}
__declspec(dllexport) VOID CALLBACK destructor(void *value){if(value==(void *)23) destroyed++;}
__declspec(dllexport) DWORD WINAPI worker(void *arg)
{
    VERIFY(GetCurrentThreadId()==worker_id && !TlsGetValue(tls) && !FlsGetValue(fls));
    VERIFY(FlsSetValue(fls,(void *)23));
    AcquireSRWLockExclusive(&lock);
    ready=*(DWORD *)arg;
    WakeConditionVariable(&cv);
    ReleaseSRWLockExclusive(&lock);
    return 0;
}
typedef union Procedure {
    FARPROC raw;
    BOOL (WINAPI *wait)(volatile VOID *,VOID *,SIZE_T,DWORD);
    void (WINAPI *wake)(VOID *);
    HRESULT (WINAPI *describe)(HANDLE,PCWSTR);
} Procedure;
static Procedure wake_one;
static DWORD address;
__declspec(dllexport) DWORD WINAPI notify(void *arg)
{
    CRITICAL_SECTION *cs=arg;
    EnterCriticalSection(cs);
    address=7;
    wake_one.wake(&address);
    LeaveCriticalSection(cs);
    return 0;
}
static int address_test(void)
{
    HMODULE kernel=GetModuleHandleW(L"kernel32.dll");
    Procedure wait,describe,wake_all;
    wait.raw=GetProcAddress(kernel,"WaitOnAddress");
    wake_one.raw=GetProcAddress(kernel,"WakeByAddressSingle");
    wake_all.raw=GetProcAddress(kernel,"WakeByAddressAll");
    describe.raw=GetProcAddress(kernel,"SetThreadDescription");
    VERIFY(kernel && wait.raw && wake_one.raw && wake_all.raw && describe.raw);
    CRITICAL_SECTION cs;
    VERIFY(InitializeCriticalSectionAndSpinCount(&cs,16));
    EnterCriticalSection(&cs);
    VERIFY(!SleepConditionVariableCS(&cv,&cs,1) && GetLastError()==ERROR_TIMEOUT);
    LeaveCriticalSection(&cs);
    DWORD zero=0;
    HANDLE t=CreateThread(NULL,0,notify,&cs,0,NULL);
    VERIFY(t);
    CHECK(describe.describe(t,L"Audio"));
    VERIFY(wait.wait(&address,&zero,4,50) && address==7);
    VERIFY(wait.wait(&address,&zero,4,0));
    wake_all.wake(&address);
    VERIFY(WaitForSingleObject(t,100)==0 && CloseHandle(t));
    DeleteCriticalSection(&cs);
    return 0;
}
static int services(void)
{
    DWORD bytes=0;
    static BYTE info[512];
    VERIFY(!GetLogicalProcessorInformationEx(RelationAll,NULL,&bytes) && GetLastError()==122);
    VERIFY(bytes<=sizeof info && bytes>96);
    DWORD short_size=8;
    VERIFY(!GetLogicalProcessorInformationEx(RelationAll,(void *)info,&short_size) && bytes==short_size);
    VERIFY(GetLogicalProcessorInformationEx(RelationAll,(void *)info,&bytes));
    DWORD mask=0;
    for(DWORD offset=0;offset<bytes;){
        PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX row=(void *)(info+offset);
        VERIFY(row->Size && row->Size<=bytes-offset);
        if(row->Relationship==RelationProcessorCore) mask|=(DWORD)row->Processor.GroupMask[0].Mask;
        offset+=row->Size;
    }
    VERIFY(mask==3);
    void *result=NULL;
    VERIFY(InitOnceExecuteOnce(&once,init,info,&result) && result==info);
    VERIFY(InitOnceExecuteOnce(&once,init,NULL,&result) && result==info && initialized==1);
    tls=TlsAlloc();fls=FlsAlloc(destructor);
    VERIFY(TlsSetValue(tls,info) && FlsSetValue(fls,(void *)7));
    InitializeSRWLock(&lock);InitializeConditionVariable(&cv);
    AcquireSRWLockShared(&lock);
    VERIFY(!TryAcquireSRWLockExclusive(&lock));
    ReleaseSRWLockShared(&lock);
    AcquireSRWLockExclusive(&lock);
    HANDLE thread=CreateThread(NULL,0,worker,&mask,CREATE_SUSPENDED,&worker_id);
    VERIFY(thread && worker_id>1 && SetThreadPriority(thread,1));
    VERIFY(ResumeThread(thread)==1);
    SwitchToThread();
    VERIFY(!ready && SleepConditionVariableSRW(&cv,&lock,100,0));
    VERIFY(ready==3 && !TryAcquireSRWLockExclusive(&lock));
    VERIFY(!SleepConditionVariableSRW(&cv,&lock,0,0) && GetLastError()==ERROR_TIMEOUT);
    ReleaseSRWLockExclusive(&lock);
    VERIFY(WaitForSingleObject(thread,100)==0 && destroyed==1);
    VERIFY(TlsGetValue(tls)==info && FlsGetValue(fls)==(void *)7 && TlsFree(tls) && FlsFree(fls));
    CloseHandle(thread);
    VERIFY(!address_test());
    DWORD old;
    MEMORY_BASIC_INFORMATION mem;
    BYTE *p=VirtualAlloc(NULL,8192,MEM_RESERVE,PAGE_READWRITE);
    VERIFY(p && VirtualQuery(p,&mem,sizeof mem)==sizeof mem && mem.State==MEM_RESERVE);
    VERIFY(VirtualAlloc(p,4096,MEM_COMMIT,PAGE_READWRITE)==p);
    p[0]=42;
    VERIFY(VirtualProtect(p,16,PAGE_READONLY,&old) && old==PAGE_READWRITE);
    VERIFY(VirtualQuery(p,&mem,sizeof mem) && mem.Protect==PAGE_READONLY && mem.RegionSize==4096);
    VERIFY(VirtualFree(p,4096,MEM_DECOMMIT) && VirtualAlloc(p,4096,MEM_COMMIT,PAGE_READWRITE)==p && !p[0]);
    VERIFY(VirtualFree(p,0,MEM_RELEASE));
    return 0;
}
static int files(void)
{
    static WCHAR home[260],full[260];
    WCHAR *folder,*leaf;
    CHECK(SHGetKnownFolderPath(&roaming,0,NULL,&folder));
    CHECK(SHGetFolderPathW(NULL,CSIDL_APPDATA,NULL,0,home));
    VERIFY(folder[0]=='G' && home[3]=='U' && folder[6]==home[6]);
    CoTaskMemFree(folder);
    VERIFY(GetModuleFileNameW(NULL,full,260) && full[0]=='G');
    VERIFY(GetFullPathNameW(L"G:\\bin\\x64\\..\\..\\User\\probe.dat",260,full,&leaf) && leaf==full+8);
    HANDLE f=CreateFileW(full,GENERIC_WRITE|GENERIC_READ,0,NULL,CREATE_ALWAYS,0,NULL);
    DWORD n=0,val=0x12345678;
    VERIFY(f!=INVALID_HANDLE_VALUE && WriteFile(f,&val,4,&n,NULL) && n==4);
    LARGE_INTEGER zero,pos;
    zero.QuadPart=0;
    VERIFY(SetFilePointerEx(f,zero,&pos,FILE_BEGIN) && !pos.QuadPart);
    FILE_STANDARD_INFO meta;
    VERIFY(GetFileInformationByHandleEx(f,FileStandardInfo,&meta,sizeof meta) && meta.EndOfFile.QuadPart==4);
    HANDLE map=CreateFileMappingW(f,NULL,PAGE_READWRITE,0,0,NULL);
    VERIFY(map && !MapViewOfFile(map,FILE_MAP_READ,0,1,0));
    DWORD *v=MapViewOfFile(map,FILE_MAP_WRITE,0,0,4);
    VERIFY(v && *v==val && CloseHandle(map));
    *v=76543;
    VERIFY(UnmapViewOfFile(v) && ReadFile(f,&val,4,&n,NULL) && n==4 && val==76543);
    VERIFY(CloseHandle(f));
    static WIN32_FIND_DATAW row;
    HANDLE find=FindFirstFileExW(L"G:\\User\\*.dat",FindExInfoBasic,&row,FindExSearchNameMatch,NULL,0);
    VERIFY(find!=INVALID_HANDLE_VALUE && row.nFileSizeLow==4);
    VERIFY(FindNextFileW(find,&row) && row.nFileSizeLow==6);
    VERIFY(!FindNextFileW(find,&row) && GetLastError()==ERROR_NO_MORE_FILES && FindClose(find));
    return 0;
}
__declspec(dllexport) LRESULT CALLBACK wnd(HWND window,UINT msg,WPARAM w,LPARAM l)
{
    (void)window;
    if(msg==WM_KEYDOWN && w=='A') messages|=1;
    if(msg==WM_MOUSEMOVE) messages|=2;
    if(msg==WM_INPUT){
        RAWINPUT packet;
        UINT size=0;
        if(GetRawInputData((HRAWINPUT)l,RID_INPUT,NULL,&size,24) || size>sizeof packet) return -1;
        if(GetRawInputData((HRAWINPUT)l,RID_INPUT,&packet,&size,24)!=size) return -1;
        if(packet.header.dwType==1 && packet.data.keyboard.VKey=='A') messages|=4;
        if(!packet.header.dwType && packet.data.mouse.lLastX==7) messages|=8;
    }
    return 0;
}
static int input_test(void)
{
    static DISPLAY_DEVICEW display;
    static DEVMODEW mode;
    display.cb=sizeof display;mode.dmSize=sizeof mode;
    VERIFY(EnumDisplayDevicesW(NULL,0,&display,0) && !EnumDisplayDevicesW(NULL,1,&display,0));
    VERIFY(EnumDisplaySettingsW(display.DeviceName,ENUM_CURRENT_SETTINGS,&mode));
    VERIFY(mode.dmPelsWidth==1280 && mode.dmPelsHeight==720);
    static WNDCLASSEXW cls;
    cls.cbSize=sizeof cls;cls.lpfnWndProc=wnd;cls.lpszClassName=L"Test";
    VERIFY(RegisterClassExW(&cls));
    HWND window=CreateWindowExW(0,L"Test",L"Test",0,0,0,32,24,NULL,NULL,NULL,NULL);
    RECT r={0,0,32,24};
    VERIFY(window && GetDpiForWindow(window)==96 && AdjustWindowRectEx(&r,WS_CAPTION,0,0) && r.top<0);
    static RAWINPUTDEVICE devices[]={{1,2,0,NULL},{1,6,0,NULL}};
    VERIFY(RegisterRawInputDevices(devices,2,sizeof devices[0]));
    MSG msg;
    while(PeekMessageW(&msg,NULL,0,0,PM_REMOVE)) VERIFY(!DispatchMessageW(&msg));
    VERIFY(messages==15);
    BYTE keys[256];
    VERIFY(GetKeyboardState(keys) && keys['A']==0x80);
    VERIFY(GetKeyState('A')<0 && GetAsyncKeyState('A')<0 && !GetAsyncKeyState('B'));
    return 0;
}
static int stream(void)
{
    BYTE *data;
    UINT padding=0;
    CHECK(IAudioRenderClient_GetBuffer(sink,64,&data));
    VERIFY(!BCryptGenRandom(NULL,data,128,BCRYPT_USE_SYSTEM_PREFERRED_RNG));
    HCRYPTPROV provider;
    VERIFY(CryptAcquireContextA(&provider,NULL,NULL,PROV_RSA_FULL,CRYPT_VERIFYCONTEXT));
    VERIFY(CryptGenRandom(provider,128,data+128) && CryptReleaseContext(provider,0));
    LARGE_INTEGER ticks,after;
    FILETIME time;
    VERIFY(QueryPerformanceCounter(&ticks));
    GetSystemTimePreciseAsFileTime(&time);
    VERIFY(QueryPerformanceCounter(&after) && after.QuadPart>ticks.QuadPart);
    *(DWORD *)data^=ticks.LowPart;
    *(DWORD *)(data+128)^=time.dwLowDateTime;
    CHECK(IAudioRenderClient_ReleaseBuffer(sink,64,0));
    CHECK(IAudioClient_GetCurrentPadding(client,&padding));
    VERIFY(padding==64);
    return 0;
}
