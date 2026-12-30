/* Freestanding SDK guest. The PE is translated, never launched. */
#include <windows.h>
#include <d3d12.h>
#include <dxcapi.h>
#include <shlobj.h>
#define REQUIRE(x) do{if(!(x)) return __LINE__;}while(0)
#define OK(x) REQUIRE(SUCCEEDED(x))
extern "C" {int _fltused;}
static INIT_ONCE once,manual;
static ULONG calls,monitors;
static BOOL CALLBACK initialize(PINIT_ONCE p,void *arg,void **context)
{
    if(p!=&once || arg!=&calls || !context) return FALSE;
    ++calls;*context=&calls;return TRUE;
}
static BOOL CALLBACK monitor(HMONITOR h,HDC dc,RECT *r,LPARAM arg)
{
    MONITORINFOEXA a;
    MONITORINFOEXW w;
    a.cbSize=sizeof a;w.cbSize=sizeof w;
    if(dc || arg!=123 || !GetMonitorInfoA(h,&a) || !GetMonitorInfoW(h,&w)) return FALSE;
    if(r->left!=11 || r->right!=99 || a.rcMonitor.right!=w.rcMonitor.right ||
       a.szDevice[0]!='D' || w.szDevice[0]!='D' || w.dwFlags!=MONITORINFOF_PRIMARY) return FALSE;
    ++monitors;return TRUE;
}
static WCHAR buffer[260];
static DEVMODEA modeA;
static DEVMODEW modeW;
static FILE_BASIC_INFO basic;
static FILE_STANDARD_INFO standard;
static WIN32_FIND_DATAW wide;
static WIN32_FIND_DATAA ansi;
static int services()
{
    void *context=nullptr;
    REQUIRE(InitOnceExecuteOnce(&once,initialize,&calls,&context) && context==&calls);
    context=nullptr;
    REQUIRE(InitOnceExecuteOnce(&once,initialize,&calls,&context) && context==&calls && calls==1);
    BOOL pending;
    REQUIRE(InitOnceBeginInitialize(&manual,0,&pending,nullptr) && pending);
    REQUIRE(InitOnceComplete(&manual,INIT_ONCE_INIT_FAILED,nullptr));
    REQUIRE(InitOnceBeginInitialize(&manual,0,&pending,nullptr) && pending);
    REQUIRE(InitOnceComplete(&manual,0,&calls));
    REQUIRE(InitOnceBeginInitialize(&manual,INIT_ONCE_CHECK_ONLY,&pending,&context) && !pending && context==&calls);
    REQUIRE(GetUserDefaultLocaleName(buffer,260)==6 && buffer[3]=='U');
    REQUIRE(!GetSystemDefaultLocaleName(buffer,3) && GetLastError()==ERROR_INSUFFICIENT_BUFFER);
    REQUIRE(GetSystemDefaultLocaleName(buffer,260)==6 && buffer[4]=='S');
    REQUIRE(LCMapStringEx(nullptr,LCMAP_UPPERCASE,L"menu",-1,buffer,260,nullptr,nullptr,0)==5);
    REQUIRE(buffer[0]=='M' && buffer[3]=='U');
    REQUIRE(CompareStringEx(nullptr,NORM_IGNORECASE,buffer,-1,L"Menu",-1,nullptr,nullptr,0)==CSTR_EQUAL);
    PWSTR desc=nullptr;
    OK(SetThreadDescription(GetCurrentThread(),L"worker"));
    OK(GetThreadDescription(GetCurrentThread(),&desc));
    REQUIRE(desc[0]=='w' && desc[5]=='r' && !LocalFree(desc));
    PWSTR folder=nullptr;
    OK(SHGetKnownFolderPath(FOLDERID_Documents,0,nullptr,&folder));
    REQUIRE(folder[0]=='G' && folder[8]=='D' && !(UINT_PTR(folder)&15));
    CoTaskMemFree(folder);
    RECT clip={11,12,99,81};
    REQUIRE(EnumDisplayMonitors(nullptr,&clip,monitor,123) && monitors==1);
    modeA.dmSize=sizeof modeA;modeW.dmSize=sizeof modeW;
    REQUIRE(EnumDisplaySettingsExW(nullptr,ENUM_CURRENT_SETTINGS,&modeW,0));
    REQUIRE(EnumDisplaySettingsExA(nullptr,0,&modeA,0) && modeA.dmPelsWidth==modeW.dmPelsWidth);
    REQUIRE(ShowCursor(TRUE)==0);
    POINT pt;
    REQUIRE(SetCursorPos(110,-5) && GetCursorPos(&pt) && pt.x==98 && pt.y==12);
    REQUIRE(ClipCursor(nullptr));
    RECT r={0,0,200,100};
    REQUIRE(AdjustWindowRectEx(&r,WS_OVERLAPPEDWINDOW,FALSE,0));
    HWND w=CreateWindowExA(0,"W64","menu",WS_OVERLAPPEDWINDOW,1,2,r.right-r.left,r.bottom-r.top,
                           nullptr,nullptr,nullptr,nullptr);
    REQUIRE(w && GetClientRect(w,&r) && r.right==200 && r.bottom==100);
    REQUIRE(GetWindowRect(w,&r) && r.left==1);
    REQUIRE(ClientToScreen(w,&pt) && ScreenToClient(w,&pt) && pt.x==98 && pt.y==12);
    REQUIRE(!SetWindowLongPtrA(w,GWLP_USERDATA,123) && GetWindowLongPtrA(w,GWLP_USERDATA)==123);
    REQUIRE(SetWindowTextA(w,"save") && GetWindowTextLengthA(w)==4);
    char title[8];
    REQUIRE(GetWindowTextA(w,title,8)==4 && title[0]=='s' && DestroyWindow(w));
    HANDLE h=CreateFileW(L"G:\\main.hlsl",GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr);
    REQUIRE(h!=INVALID_HANDLE_VALUE);
    REQUIRE(GetFinalPathNameByHandleW(h,buffer,260,0)==16 && buffer[4]=='G');
    REQUIRE(GetFileInformationByHandleEx(h,FileNameInfo,buffer,sizeof buffer));
    REQUIRE(buffer[0]==20 && buffer[2]=='\\' && buffer[3]=='m');
    REQUIRE(GetFileInformationByHandleEx(h,FileBasicInfo,&basic,sizeof basic));
    REQUIRE(GetFileInformationByHandleEx(h,FileStandardInfo,&standard,sizeof standard) && standard.EndOfFile.QuadPart>0);
    REQUIRE(CloseHandle(h));
    h=FindFirstFileExW(L"G:\\test*",FindExInfoBasic,&wide,FindExSearchLimitToDirectories,nullptr,0);
    REQUIRE(h!=INVALID_HANDLE_VALUE && (wide.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) && FindClose(h));
    h=FindFirstFileExA("G:\\main.*",FindExInfoStandard,&ansi,FindExSearchNameMatch,nullptr,0);
    REQUIRE(h!=INVALID_HANDLE_VALUE && ansi.cFileName[0]=='m' && FindClose(h));
    REQUIRE(CreateDirectoryW(L"G:\\testdir",nullptr));
    REQUIRE(RemoveDirectoryA("G:\\testdir") && !RemoveDirectoryW(L"G:\\"));
    REQUIRE(!RemoveDirectoryW(L"G:\\assetdir"));
    return 0;
}
static ID3D12Device *device;
static D3D12_ROOT_SIGNATURE_DESC sig;
static D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline;
static LPCWSTR args[]={L"-E",L"main",L"-T",L"cs_6_0",L"-HV",L"2021",L"-O3",L"-Qstrip_reflect",L"-no-warnings"};
extern "C" int entry(UINT available)
{
    IDxcUtils *utils;
    IDxcCompiler3 *compiler;
    OK(DxcCreateInstance(CLSID_DxcUtils,IID_PPV_ARGS(&utils)));
    OK(DxcCreateInstance(CLSID_DxcCompiler,IID_PPV_ARGS(&compiler)));
    IDxcBlobEncoding *a,*b;
    IDxcBlob *sub;
    IDxcBlobUtf8 *utf;
    char value[]="xy";
    OK(utils->CreateBlob(value,2,CP_UTF8,&a));
    OK(utils->CreateBlobFromPinned(value,2,CP_UTF8,&b));
    value[1]='z';
    REQUIRE(((char *)a->GetBufferPointer())[1]=='y' && ((char *)b->GetBufferPointer())[1]=='z');
    OK(utils->CreateBlobFromBlob(a,1,1,&sub));a->Release();b->Release();
    OK(utils->GetBlobAsUtf8(sub,&utf));sub->Release();
    REQUIRE(utf->GetStringLength()==1 && utf->GetStringPointer()[0]=='y');
    utf->Release();
    UINT cp=CP_UTF8;
    REQUIRE(FAILED(utils->LoadFile(L"..\\outside",&cp,&a)) && !a);
    OK(utils->LoadFile(L"G:\\main.hlsl",&cp,&a));
    BOOL known;
    OK(a->GetEncoding(&known,&cp));REQUIRE(known && cp==CP_UTF8);
    DxcBuffer src={a->GetBufferPointer(),a->GetBufferSize(),cp};
    IDxcResult *result=nullptr;
    if(available) OK(D3D12CreateDevice(nullptr,D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device)));
    RECT clip={11,12,99,81};
    REQUIRE(ClipCursor(&clip) && ShowCursor(FALSE)==-1);
    HRESULT hr=compiler->Compile(&src,args,ARRAYSIZE(args),nullptr,IID_PPV_ARGS(&result));
    a->Release();
    if(!available){
        REQUIRE(hr==E_NOTIMPL && !result);
        compiler->Release();utils->Release();return services();
    }
    OK(hr);
    HRESULT status;
    OK(result->GetStatus(&status));OK(status);
    REQUIRE(result->HasOutput(DXC_OUT_OBJECT) && result->HasOutput(DXC_OUT_SHADER_HASH));
    REQUIRE(result->GetNumOutputs()>=3 && result->GetOutputByIndex(0)==DXC_OUT_OBJECT);
    IDxcBlob *object,*again,*hash;
    OK(result->GetOutput(DXC_OUT_OBJECT,IID_PPV_ARGS(&object),nullptr));
    IDxcBlob *reflection;
    OK(result->GetOutput(DXC_OUT_REFLECTION,IID_PPV_ARGS(&reflection),nullptr));
    REQUIRE(reflection->GetBufferSize()>0);reflection->Release();
    OK(result->GetOutput(DXC_OUT_SHADER_HASH,IID_PPV_ARGS(&hash),nullptr));
    REQUIRE(hash->GetBufferSize()==20);hash->Release();
    OK(result->GetResult(&again));REQUIRE(again==object);again->Release();
    result->Release();
    REQUIRE(object->GetBufferSize()>32 && *(DWORD *)object->GetBufferPointer()==0x43425844);
    ID3DBlob *blob;
    OK(D3D12SerializeRootSignature(&sig,D3D_ROOT_SIGNATURE_VERSION_1,&blob,nullptr));
    OK(device->CreateRootSignature(0,blob->GetBufferPointer(),blob->GetBufferSize(),IID_PPV_ARGS(&pipeline.pRootSignature)));
    blob->Release();
    pipeline.CS={object->GetBufferPointer(),object->GetBufferSize()};
    ID3D12PipelineState *pso;
    OK(device->CreateComputePipelineState(&pipeline,IID_PPV_ARGS(&pso)));
    object->Release();
    DxcBuffer bad={"bad shader",10,CP_UTF8};
    OK(compiler->Compile(&bad,args,ARRAYSIZE(args),nullptr,IID_PPV_ARGS(&result)));
    OK(result->GetStatus(&status));REQUIRE(FAILED(status) && !result->HasOutput(DXC_OUT_OBJECT));
    OK(result->GetOutput(DXC_OUT_ERRORS,IID_PPV_ARGS(&utf),nullptr));
    REQUIRE(utf->GetStringLength()>0 && utf->GetStringPointer()[0]);utf->Release();
    OK(result->GetErrorBuffer(&b));REQUIRE(b->GetBufferSize()>1);
    b->Release();result->Release();compiler->Release();utils->Release();
    int line=services();
    pso->Release();pipeline.pRootSignature->Release();device->Release();
    return line;
}
