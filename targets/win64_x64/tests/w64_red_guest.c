/* Synthetic PE. Its import library names sl.interposer.dll without loading it. */
#define COBJMACROS
#define DIRECTINPUT_VERSION 0x0800
#include <d3d12.h>
#include <dxgi1_6.h>
#include <dinput.h>
#include <xinput.h>
#include <shlobj.h>
#include <winhttp.h>
#include <mmsystem.h>
#define CHECK(x) do {if(FAILED(x)) return __LINE__;} while(0)
#define VERIFY(x) do {if(!(x)) return __LINE__;} while(0)
#define RET(x) (void **)&(x)
#include "w64_endpoint.h"
int _fltused;
__declspec(dllimport) BOOL WINAPI InternetGetConnectedState(DWORD *,DWORD);
static HANDLE file,port,timer;
static OVERLAPPED op;
static DWORD header[3];
static BYTE bytes[65536];
static ID3D12Device *device;
static D3D12_GRAPHICS_PIPELINE_STATE_DESC desc;
static D3D12_INPUT_ELEMENT_DESC elements[32];
static D3D12_DESCRIPTOR_RANGE ranges[]={
    {D3D12_DESCRIPTOR_RANGE_TYPE_CBV,14,0,0,0},
    {D3D12_DESCRIPTOR_RANGE_TYPE_SRV,128,0,0,14},
    {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER,16,0,0,0}};
static D3D12_ROOT_PARAMETER params[2];
static D3D12_VERSIONED_ROOT_SIGNATURE_DESC sig;
static int graphics(void)
{
    ID3DBlob *blob;
    ID3D12PipelineState *pso;
    for(UINT i=0;i<2;i++){
        params[i].ParameterType=D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[i].DescriptorTable.NumDescriptorRanges=i?1:2;
        params[i].DescriptorTable.pDescriptorRanges=ranges+2*i;
    }
    sig.Version=D3D_ROOT_SIGNATURE_VERSION_1;
    sig.Desc_1_0.NumParameters=2;sig.Desc_1_0.pParameters=params;
    sig.Desc_1_0.Flags=D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    CHECK(D3D12SerializeVersionedRootSignature(&sig,&blob,NULL));
    ID3D10Blob_Release(blob);
    CHECK(D3D12SerializeRootSignature(&sig.Desc_1_0,sig.Version,&blob,NULL));
    CHECK(ID3D12Device_CreateRootSignature(device,0,ID3D10Blob_GetBufferPointer(blob),
        ID3D10Blob_GetBufferSize(blob),&IID_ID3D12RootSignature,RET(desc.pRootSignature)));
    ID3D10Blob_Release(blob);
    desc.VS.pShaderBytecode=bytes;desc.VS.BytecodeLength=header[0];
    desc.PS.pShaderBytecode=bytes+header[0];desc.PS.BytecodeLength=header[1];
    for(UINT i=0;i<header[2];i++){
        BYTE *p=bytes+header[0]+header[1]+24*i;
        elements[i].SemanticName=(char *)p;
        elements[i].SemanticIndex=*(UINT *)(p+16);
        elements[i].Format=*(UINT *)(p+20)==1?DXGI_FORMAT_R32G32B32A32_UINT:DXGI_FORMAT_R32G32B32A32_FLOAT;
        elements[i].AlignedByteOffset=i*16;
    }
    desc.InputLayout.NumElements=header[2];desc.InputLayout.pInputElementDescs=elements;
    desc.PrimitiveTopologyType=D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    desc.SampleMask=~0u;desc.SampleDesc.Count=1;
    desc.RasterizerState.FillMode=D3D12_FILL_MODE_SOLID;
    desc.RasterizerState.CullMode=D3D12_CULL_MODE_NONE;
    desc.BlendState.RenderTarget[0].RenderTargetWriteMask=15;
    desc.NumRenderTargets=1;desc.RTVFormats[0]=DXGI_FORMAT_R8G8B8A8_UNORM;
    CHECK(ID3D12Device_CreateGraphicsPipelineState(device,&desc,&IID_ID3D12PipelineState,RET(pso)));
    return 0;
}
static IDirectInput8W *di;
static IDirectInputDevice8W *devices[3];
static DIDATAFORMAT format;
static BYTE state[272];
__declspec(dllexport) BOOL CALLBACK enumerate(const DIDEVICEINSTANCEW *row,void *user)
{
    IDirectInputDevice8W *dev;
    DWORD kind=GET_DIDEVICE_TYPE(row->dwDevType);
    if(row->dwSize!=sizeof *row || user!=di ||
       FAILED(IDirectInput8_CreateDevice(di,&row->guidInstance,&dev,NULL))) return FALSE;
    format.dwSize=sizeof format;
    format.dwDataSize=kind==DI8DEVTYPE_KEYBOARD?256:kind==DI8DEVTYPE_MOUSE?20:272;
    if(FAILED(IDirectInputDevice8_SetDataFormat(dev,&format)) ||
       FAILED(IDirectInputDevice8_SetCooperativeLevel(dev,(HWND)1,DISCL_NONEXCLUSIVE|DISCL_BACKGROUND)) ||
       FAILED(IDirectInputDevice8_Acquire(dev))) return FALSE;
    devices[kind==DI8DEVTYPE_KEYBOARD?0:kind==DI8DEVTYPE_MOUSE?1:2]=dev;
    return TRUE;
}
static int controls(void)
{
    XINPUT_STATE pad;
    XINPUT_CAPABILITIES caps;
    XINPUT_VIBRATION motors={12,34};
    VERIFY(!XInputGetCapabilities(0,0,&caps) && caps.Type==1);
    VERIFY(!XInputGetState(0,&pad) && pad.dwPacketNumber==1 && pad.Gamepad.wButtons==XINPUT_GAMEPAD_A);
    union {FARPROC address;void (WINAPI *enable)(BOOL);} api;
    api.address=GetProcAddress(LoadLibraryA("xinput1_4.dll"),"XInputEnable");
    VERIFY(api.address);
    api.enable(FALSE);
    VERIFY(!XInputGetState(0,&pad) && !pad.Gamepad.wButtons && pad.dwPacketNumber==2);
    api.enable(TRUE);
    VERIFY(!XInputGetState(0,&pad) && pad.dwPacketNumber==3 && pad.Gamepad.sThumbLX==8192);
    VERIFY(!XInputSetState(0,&motors));
    CHECK(DirectInput8Create(NULL,0x800,&IID_IDirectInput8W,RET(di),NULL));
    CHECK(IDirectInput8_EnumDevices(di,DI8DEVCLASS_ALL,enumerate,di,DIEDFL_ATTACHEDONLY));
    for(int i=0;i<3;i++){
        IDirectInputDevice8W *dev=devices[i];
        VERIFY(dev);
        CHECK(IDirectInputDevice8_Poll(dev));
        CHECK(IDirectInputDevice8_GetDeviceState(dev,(i==0?256:i==1?20:272),state));
        if(i==0) VERIFY(state[DIK_A]==128);
        if(i==1) VERIFY(*(LONG *)state==7 && state[12]==128);
        if(i==2) VERIFY(state[48]==128 && *(LONG *)state==40960);
        IDirectInputDevice8_Unacquire(dev);IDirectInputDevice8_Release(dev);
    }
    IDirectInput8_Release(di);
    return 0;
}
static const ULONG_PTR token=0x123456789abcdef0ull;
static volatile DWORD received;
__declspec(dllexport) DWORD WINAPI receive(void *arg)
{
    DWORD n;
    ULONG_PTR key;
    OVERLAPPED *packet;
    if(GetQueuedCompletionStatus(arg,&n,&key,&packet,100) && !packet && n==7 && key==8)
        received=GetCurrentProcessorNumber()+1;
    return 0;
}
static int io(void)
{
    DWORD n;
    ULONG_PTR key;
    OVERLAPPED *packet;
    VERIFY(GetQueuedCompletionStatus(port,&n,&key,&packet,0));
    VERIFY(packet==&op && n==12 && key==token && HasOverlappedIoCompleted(&op));
    VERIFY(GetOverlappedResult(file,&op,&n,FALSE) && n==12);
    VERIFY(WaitForSingleObject(op.hEvent,0)==0 && WaitForSingleObject(op.hEvent,0)==WAIT_TIMEOUT);
    HANDLE worker=CreateThread(NULL,0,receive,port,CREATE_SUSPENDED,NULL);
    VERIFY(worker && SetThreadAffinityMask(worker,2)==3 && ResumeThread(worker)==1);
    Sleep(0);
    VERIFY(!received && PostQueuedCompletionStatus(port,7,8,NULL));
    Sleep(0);
    VERIFY(WaitForSingleObject(worker,0)==0 && received==2 && CloseHandle(worker));
    op.Offset=16;
    op.hEvent=(HANDLE)((ULONG_PTR)op.hEvent|1);
    VERIFY(ReadFile(file,bytes,sizeof bytes,NULL,&op));
    VERIFY(GetOverlappedResultEx(file,&op,&n,0,FALSE) && header[2]<=32 &&
           n==header[0]+header[1]+24*header[2]);
    VERIFY(!GetQueuedCompletionStatus(port,&n,&key,&packet,1) && !packet && GetLastError()==WAIT_TIMEOUT);
    VERIFY(WaitForSingleObject(timer,0)==WAIT_TIMEOUT && WaitForSingleObject(timer,3)==0);
    VERIFY(WaitForSingleObject(timer,0)==WAIT_TIMEOUT && WaitForSingleObject(timer,3)==0);
    VERIFY(CancelWaitableTimer(timer) && CloseHandle(timer));
    op.Offset=0x100000;
    VERIFY(!ReadFile(file,bytes,4,NULL,&op) && GetLastError()==ERROR_HANDLE_EOF);
    VERIFY(!GetOverlappedResult(file,&op,&n,FALSE) && GetLastError()==ERROR_HANDLE_EOF);
    VERIFY(CloseHandle(file) && CloseHandle(port));
    return 0;
}
static int save(void)
{
    WCHAR *folder;
    static WCHAR path[128];
    static const WCHAR leaf[]=L"\\The Witcher 3\\settings";
    CHECK(SHGetKnownFolderPath(&FOLDERID_LocalAppData,0,NULL,&folder));
    VERIFY(folder[16]=='L');CoTaskMemFree(folder);
    CHECK(SHGetKnownFolderPath(&FOLDERID_RoamingAppData,0,NULL,&folder));
    VERIFY(folder[16]=='R');CoTaskMemFree(folder);
    CHECK(SHGetKnownFolderPath(&FOLDERID_Documents,0,NULL,&folder));
    UINT i=0;
    while(folder[i] && i<80){path[i]=folder[i];i++;}
    for(UINT j=0;j<sizeof leaf/2;j++) path[i+j]=leaf[j];
    CoTaskMemFree(folder);
    HANDLE h=CreateFileW(path,GENERIC_WRITE,0,NULL,CREATE_ALWAYS,FILE_FLAG_OVERLAPPED,NULL);
    VERIFY(h!=INVALID_HANDLE_VALUE);
    op.Offset=4;op.hEvent=NULL;
    DWORD n;
    VERIFY(WriteFile(h,bytes,4,NULL,&op) && GetOverlappedResult(h,&op,&n,TRUE) && n==4);
    VERIFY(CloseHandle(h));
    return 0;
}
static int audio(void)
{
    BYTE *data;
    CHECK(IAudioRenderClient_GetBuffer(sink,64,&data));
    for(int i=0;i<64;i++){((short *)data)[2*i]=(short)(100+i);((short *)data)[2*i+1]=(short)(-100-i);}
    CHECK(IAudioRenderClient_ReleaseBuffer(sink,64,0));
    static WAVEFORMATEX fmt={WAVE_FORMAT_PCM,2,48000,192000,4,16,0};
    static WAVEHDR block;
    HWAVEOUT wave;
    block.lpData=(LPSTR)data;block.dwBufferLength=256;
    VERIFY(!waveOutOpen(&wave,WAVE_MAPPER,&fmt,0,0,0));
    VERIFY(!waveOutPrepareHeader(wave,&block,sizeof block) && !waveOutWrite(wave,&block,sizeof block));
    VERIFY((block.dwFlags&WHDR_DONE) && !waveOutUnprepareHeader(wave,&block,sizeof block));
    VERIFY(!waveOutClose(wave));
    return 0;
}
static int late_kernel(void)
{
    HMODULE kernel=GetModuleHandleA("kernel32"),wide=NULL;
    VERIFY(kernel && GetModuleHandleW(L"dir.v1/KeRnEl32")==kernel);
    VERIFY(GetModuleHandleExW(2,L".\\kernel32",&wide) && wide==kernel);
    VERIFY(!LoadLibraryA("kernel32.") && GetLastError()==126);
    union {
        FARPROC raw;
        BOOL (WINAPI *cpu)(PSYSTEM_LOGICAL_PROCESSOR_INFORMATION,PDWORD);
        BOOL (WINAPI *init)(LPCRITICAL_SECTION,DWORD);
        DWORD (WINAPI *temp)(DWORD,LPWSTR);
    } proc;
    SYSTEM_LOGICAL_PROCESSOR_INFORMATION rows[4];
    DWORD n=sizeof rows;
    proc.raw=GetProcAddress(kernel,"GetLogicalProcessorInformation");
    VERIFY(proc.raw && proc.cpu(rows,&n) && rows[1].ProcessorMask==2);
    CRITICAL_SECTION cs;
    proc.raw=GetProcAddress(kernel,"InitializeCriticalSectionAndSpinCount");
    VERIFY(proc.raw && proc.init(&cs,37) && cs.SpinCount==37 && cs.LockCount==-1);
    DeleteCriticalSection(&cs);
    WCHAR path[4],expected[4];
    proc.raw=GetProcAddress(kernel,"GetTempPath2W");
    VERIFY(proc.raw && proc.temp(0,NULL)==4 && proc.temp(4,path)==3);
    VERIFY(GetTempPathW(4,expected)==3 && !path[3]);
    for(int j=0;j<4;j++) VERIFY(path[j]==expected[j]);
    return 0;
}
static int setup(void)
{
    VERIFY(!late_kernel());
    static SYSTEM_LOGICAL_PROCESSOR_INFORMATION info[4];
    DWORD size=0;
    DWORD_PTR process,system;
    VERIFY(!GetLogicalProcessorInformation(NULL,&size) && size==sizeof info);
    VERIFY(GetLogicalProcessorInformation(info,&size) && info[1].ProcessorMask==2);
    VERIFY(GetProcessAffinityMask(GetCurrentProcess(),&process,&system) && process==3 && system==3);
    VERIFY(SetThreadAffinityMask(GetCurrentThread(),2)==3 && GetCurrentProcessorNumber()==1);
    VERIFY(!SetThreadAffinityMask(GetCurrentThread(),4) && GetLastError()==87);
    VERIFY(SetThreadIdealProcessor(GetCurrentThread(),1)==0 && SetThreadAffinityMask(GetCurrentThread(),3)==2);
    VERIFY(GetCurrentProcessorNumber()==1);
    VERIFY(!LoadLibraryW(L"Galaxy64.dll") && !LoadLibraryA("steam_api64.dll") && GetLastError()==126);
    VERIFY(!WinHttpOpen(NULL,0,NULL,NULL,0) && GetLastError()==12029);
    DWORD flags=0;
    VERIFY(!InternetGetConnectedState(&flags,0) && flags==0x20);
    BYTE *sparse=VirtualAlloc(NULL,3ull<<30,MEM_RESERVE,PAGE_READWRITE);
    VERIFY(sparse && VirtualAlloc(sparse+(2ull<<30),4096,MEM_COMMIT,PAGE_READWRITE));
    sparse[2ull<<30]=42;
    IDXGIFactory4 *factory;
    IDXGIAdapter *adapter;
    CHECK(CreateDXGIFactory(&IID_IDXGIFactory,RET(factory)));
    CHECK(CreateDXGIFactory2(0,&IID_IDXGIFactory4,RET(factory)));
    CHECK(CreateDXGIFactory1(&IID_IDXGIFactory4,RET(factory)));
    CHECK(IDXGIFactory4_EnumWarpAdapter(factory,&IID_IDXGIAdapter,RET(adapter)));
    CHECK(D3D12CreateDevice((IUnknown *)adapter,D3D_FEATURE_LEVEL_11_0,&IID_ID3D12Device,RET(device)));
    file=CreateFileW(L"test.bundle",GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,NULL);
    VERIFY(file!=INVALID_HANDLE_VALUE);
    port=CreateIoCompletionPort(file,NULL,token,1);
    VERIFY(port);
    op.Offset=4;op.hEvent=CreateEventW(NULL,FALSE,FALSE,NULL);
    VERIFY(op.hEvent && ReadFile(file,header,12,NULL,&op));
    timer=CreateWaitableTimerW(NULL,FALSE,NULL);
    LARGE_INTEGER due;
    due.QuadPart=-30000;
    VERIFY(timer && SetWaitableTimer(timer,&due,2,NULL,NULL,FALSE));
    return 0;
}
int entry(void)
{
    int result=setup();
    if(!result) result=sound();
    if(!result) result=io();
    if(!result) result=controls();
    if(!result) result=graphics();
    if(!result) result=save();
    if(!result) result=audio();
    return result;
}
