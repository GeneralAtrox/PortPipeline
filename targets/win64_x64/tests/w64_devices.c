/* Synthetic guest calls, with deterministic recorded input and no host UI. */
#define COBJMACROS
#include "w64.h"
#include "base.h"
#include <windows.h>
#include <assert.h>
struct ID3D10Effect;
#include <d3dcompiler.h>

#define BASE 0x140000000ull
#define W(s) w_copy(m,L##s,sizeof(L##s))
#define E() GET(m->d.scratch+48,4)
#define ARG(j,v) PUT(m->cpu.rsp+8+8*(j),8,v)
#define RUN(f,n,a,b,c,d) call(m,w_##f,#n,a,b,c,d)
static Machine machine;
static u8 image[0x4000];
static const WSection sections[]={{0x1000,sizeof image,0xc0000040}};
static const u32 callbacks[]={0};
static const WModule modules[]={{.name="devices.exe",.length=sizeof image,.callbacks=callbacks}};
const WProgram program={
    .base=BASE,.length=sizeof image,.sections=sections,.nsec=1,.modules=modules,.nmod=1,.arena_mib=64
};
u32 host_pads_read(HostPad pad[HOST_PADS]){pad[0].buttons=HOST_PAD_A;return 1;}
void host_pad_right_stick(u32 j,s8 *x,s8 *y){(void)j;*x=*y=0;}
static u64 call(Machine *m,Service service,const char *name,u64 a,u64 b,u64 c,u64 d)
{
    m->cpu.rcx=a;m->cpu.rdx=b;m->cpu.r8=c;m->cpu.r9=d;
    return service(m,name);
}
static u64 method(Machine *m,u64 obj,u32 k,u64 b,u64 c)
{
    return w_call(m,GET(GET(obj,8)+8*k,8),obj,b,c,0);
}
typedef struct Saved {u64 ime,joy,haptic,event,socket,wave,fx,string,ds;} Saved;
static void controls(Machine *m,Saved *s,u64 p)
{
    m->d.window=0x57000100;
    PUT(p,4,1);PUT(p+8,2,0x4141);
    assert(RUN(peripherals,GetRawInputDeviceInfoW,2,RIDI_DEVICENAME,p+8,p)==BAD64);
    assert(GET(p+8,2)==0x4141 && GET(p,4)==13 && E()==122);
    assert(RUN(peripherals,GetRawInputDeviceInfoW,2,RIDI_DEVICENAME,p+8,p)==13);
    assert(!wcscmp(w_wide(m,p+8),L"W64 Keyboard"));
    assert(!RUN(peripherals,HidD_FlushQueue,99,0,0,0) && E()==6);
    assert(!RUN(peripherals,GetPointerPenInfo,9,p,0,0));
    assert(!RUN(peripherals,RegisterTouchWindow,1,0,0,0) && E()==1400);
    assert(RUN(peripherals,RegisterTouchWindow,m->d.window,1,0,0));
    assert(RUN(peripherals,MapVirtualKeyExA,'A',0,0,0)==30);
    assert(RUN(peripherals,RegisterHotKey,0,3,0,'A'));
    INPUT in={0};in.type=INPUT_KEYBOARD;in.ki.wVk='A';
    memcpy(M(p,sizeof in),&in,sizeof in);
    assert(!RUN(peripherals,SendInput,1,p,28,0));
    assert(RUN(peripherals,SendInput,1,p,40,0)==1 && m->d.keys['A']==128);
    assert(m->d.pending==2 && m->d.messages[1].msg==WM_HOTKEY);
    in.type=INPUT_MOUSE;memset(&in.mi,0,sizeof in.mi);
    in.mi.dwFlags=MOUSEEVENTF_MOVE|MOUSEEVENTF_LEFTDOWN;in.mi.dx=10;in.mi.dy=12;
    memcpy(M(p,sizeof in),&in,sizeof in);
    assert(RUN(peripherals,SendInput,1,p,40,0)==1);
    assert(m->d.mouse_x==10 && m->d.mouse_y==12 && m->d.buttons==1);
    s->ime=RUN(peripherals,ImmCreateContext,0,0,0,0);
    assert(s->ime && RUN(peripherals,ImmAssociateContextEx,m->d.window,s->ime,0,0));
    assert(RUN(peripherals,ImmGetContext,m->d.window,0,0,0)==s->ime);
    assert(!RUN(input,XInputGetState,0,p,0,0) && GET(p+4,2)==4096);
    assert(RUN(input,XInputGetState,1,p,0,0)==1167);
    s->joy=RUN(sdl2,SDL_JoystickOpen,0,0,0,0);
    assert(s->joy && RUN(joysticks,SDL_JoystickGetAttached,s->joy,0,0,0));
    assert(!RUN(joysticks,SDL_JoystickGetAttached,77,0,0,0));
    assert(RUN(joysticks,SDL_JoystickGetGUID,p,s->joy,0,0)==p && GET(p,1)=='W');
    RUN(sdl2,SDL_JoystickGetGUIDString,p,p+16,33,0);
    assert(RUN(sdl2,SDL_JoystickGetGUIDFromString,p+64,p+16,0,0)==p+64);
    assert(!memcmp(R(p,16),R(p+64,16),16));
    assert(!RUN(joysticks,SDL_GameControllerHasSensor,s->joy,1,0,0));
    assert(RUN(joysticks,SDL_JoystickSetLED,s->joy,1,2,3)==BAD64);
    assert(!RUN(joysticks,SDL_JoystickRumble,s->joy,11,12,100));
    assert(m->d.rumble[0]==0xc000b);
    s->haptic=RUN(sdl2,SDL_HapticOpenFromJoystick,s->joy,0,0,0);
    PUT(p,2,4);PUT(p+4,4,30);PUT(p+8,4,0x10002);
    assert(s->haptic && !RUN(joysticks,SDL_HapticNewEffect,s->haptic,p,0,0));
    assert(!RUN(joysticks,SDL_HapticRunEffect,s->haptic,0,2,0) && m->d.rumble[0]==0x10002);
}
static void streams(Machine *m,u64 event,u64 p)
{
    u64 server=RUN(socket_ex,WSASocketA,2,1,6,0),client=RUN(socket_ex,WSASocketA,2,1,6,0);
    PUT(p,4,0x34120002);PUT(p+4,4,0x0100007f);
    assert(!RUN(sockets,bind,server,p,16,0) && !RUN(sockets,listen,server,1,0,0));
    assert(!RUN(socket_ex,WSAEventSelect,server,event,8,0));
    assert(!RUN(sockets,connect,client,p,16,0) && GET(event,4));
    assert(!RUN(socket_ex,WSAEnumNetworkEvents,server,event,p+16,0) && GET(p+16,4)==8);
    u64 peer=RUN(sockets,accept,server,0,0,0);
    assert(peer!=BAD64 && !RUN(socket_ex,WSAEventSelect,peer,event,33,0));
    assert(RUN(sockets,send,client,p,4,0)==4 && GET(event,4));
    assert(!RUN(socket_ex,WSAEnumNetworkEvents,peer,event,p+16,0) && GET(p+16,4)==1);
    assert(RUN(sockets,recv,peer,p+64,4,0)==4 && GET(p+64,4)==GET(p,4));
    assert(!RUN(socket_ex,shutdown,client,1,0,0) && GET(event,4));
    assert(!RUN(socket_ex,WSAEnumNetworkEvents,peer,event,p+16,0) && GET(p+16,4)==32);
    assert(!RUN(sockets,recv,peer,p,4,0));
    assert(RUN(sockets,send,client,p,4,0)==BAD64 && E()==10058);
    assert(!RUN(sockets,closesocket,client,0,0,0));
    assert(!RUN(sockets,closesocket,peer,0,0,0));
    assert(!RUN(sockets,closesocket,server,0,0,0));
    assert(RUN(socket_ex,WSAResetEvent,event,0,0,0));
}
static void network(Machine *m,Saved *s,u64 p)
{
    assert(!RUN(socket_ex,WSASetEvent,5,0,0,0) && E()==6);
    s->event=RUN(socket_ex,WSACreateEvent,0,0,0,0);
    assert(s->event);PUT(p,8,s->event);ARG(4,0);
    assert(RUN(socket_ex,WSAWaitForMultipleEvents,1,p,0,0)==WAIT_TIMEOUT);
    assert(RUN(socket_ex,WSASetEvent,s->event,0,0,0));
    assert(!RUN(socket_ex,WSAWaitForMultipleEvents,1,p,0,0));
    assert(RUN(socket_ex,WSAResetEvent,s->event,0,0,0));
    streams(m,s->event,p+512);
    s->socket=RUN(socket_ex,WSASocketA,2,2,17,0);
    assert(s->socket!=BAD64 && !RUN(socket_ex,WSAEventSelect,s->socket,s->event,2,0));
    assert(GET(s->event,4)==1);
    assert(!RUN(socket_ex,WSAEnumNetworkEvents,s->socket,s->event,p+8,0));
    assert(GET(p+8,4)==2 && !GET(s->event,4));
    PUT(p+64,8,s->socket);PUT(p+72,2,0x10);
    assert(RUN(socket_ex,WSAPoll,p+64,1,0,0)==1 && GET(p+74,2)==16);
    assert(RUN(socket_ex,shutdown,0xdead,2,0,0)==BAD64 && E()==10038);
    assert(RUN(sockets,sendto,s->socket,p,1,0)==BAD64 && E()==10051);
    u64 text=W("127.0.0.1:80");
    ARG(4,p+88);PUT(p+88,4,2);
    assert(RUN(address_ex,WSAStringToAddressW,text,2,0,p+96)==BAD64 && GET(p+88,4)==16);
    assert(!RUN(address_ex,WSAStringToAddressW,text,2,0,p+96) && GET(p+98,2)==0x5000);
    assert(!RUN(address_ex,inet_ntop,2,p+100,p+120,5) && E()==10014);
    assert(RUN(address_ex,InetNtopW,2,p+100,p+120,16) && !wcscmp(w_wide(m,p+120),L"127.0.0.1"));
    assert(!strcmp(STR(RUN(address_ex,inet_ntoa,0x0100007f,0,0,0)),"127.0.0.1"));
    assert(RUN(address_ex,WinHttpGetDefaultProxyConfiguration,p+160,0,0,0) && GET(p+160,4)==1);
    assert(!RUN(address_ex,WinHttpGetProxyForUrl,1,text,p,p+160) && E()==6);
    assert(RUN(address_ex,WinHttpGetIEProxyConfigForCurrentUser,p+160,0,0,0));
    assert(!GET(p+160,8) && !GET(p+184,8));
    PUT(p+200,4,2);
    assert(RUN(address_ex,GetIpForwardTable,p+160,p+200,0,0)==122 && GET(p+200,4)==4);
    assert(!RUN(address_ex,GetIpForwardTable,p+160,p+200,0,0) && !GET(p+160,4));
    ARG(4,p+200);
    assert(RUN(address_ex,DnsQuery_A,w_copy(m,"a.test",7),1,0,0)==9852 && !GET(p+200,8));
    ARG(4,0);
    assert(RUN(address_ex,IdnToAscii,0,W("a.test"),UINT32_MAX,0)==7);
    u64 h=RUN(address_ex,IcmpCreateFile,0,0,0,0);
    assert(!RUN(address_ex,IcmpSendEcho,h,0,0,0) && E()==11002);
    assert(RUN(address_ex,IcmpCloseHandle,h,0,0,0) && !RUN(address_ex,IcmpCloseHandle,h,0,0,0));
    u64 host=w_copy(m,"remote.invalid",15);
    ARG(4,512);h=RUN(socket_ex,WSAAsyncGetHostByName,m->d.window,WM_USER,host,p+256);
    assert(h && !RUN(socket_ex,WSACancelAsyncRequest,h,0,0,0));
    assert(RUN(socket_ex,WSACancelAsyncRequest,h,0,0,0)==BAD64);
    ARG(4,0);ARG(5,p+200);ARG(6,0);ARG(7,0);ARG(8,0);ARG(9,p+208);
    assert(RUN(address_ex,GetAddrInfoExW,W("remote.invalid"),0,0,0)==11001 && !GET(p+200,8));
    ARG(7,p+216);PUT(p+240,8,s->event);
    assert(RUN(address_ex,GetAddrInfoExW,W("localhost"),0,0,0)==997);
    assert(!RUN(address_ex,GetAddrInfoExCancel,p+208,0,0,0) && GET(s->event,4));
    assert(!GET(p+200,8) && !GET(p+208,8));
    assert(RUN(address_ex,GetAddrInfoExW,W("localhost"),W("80"),0,0)==997);
    assert(!GET(s->event,4) && GET(p+208,8));
}
static void audio_test(Machine *m,Saved *s,u64 p)
{
    static const u16 fmt[]={1,2,48000,0,60928,2,4,16,0};
    assert(RUN(audio,waveOutGetDevCapsA,0,p,50,0)==11);
    assert(!RUN(audio,waveOutGetDevCapsA,0,p,52,0) && GET(p+44,2)==2);
    assert(RUN(audio,waveInGetDevCapsA,0,p,48,0)==2);
    ARG(4,0);ARG(5,0);
    assert(!RUN(audio,waveOutOpen,p,0,w_copy(m,fmt,sizeof fmt),0));s->wave=GET(p,8);
    PUT(p,8,w_alloc(m,192));PUT(p+8,4,192);PUT(p+24,4,0);
    assert(!RUN(audio,waveOutPrepareHeader,s->wave,p,48,0));
    assert(!RUN(audio,waveOutWrite,s->wave,p,48,0));
    PUT(p,4,2);
    assert(!RUN(audio,waveOutGetPosition,s->wave,p,12,0) && GET(p+4,4)==48);
    assert(RUN(audio,waveOutReset,0,0,0,0)==5);
    assert(!RUN(xaudio2,XAudio2Create,p,0,1,0) && GET(p,8));
    assert(RUN(effects,DirectSoundCaptureCreate8,0,p,0,0)==0x88780078 && !GET(p,8));
    assert(!RUN(effects,DirectSoundCreate,0,p,0,0));s->ds=GET(p,8);
    PUT(p,4,96);assert(!method(m,s->ds,4,p,0) && GET(p+8,4)==100);
    const u8 cls[]={1,0xc0,11,169,151,232,151,232,116,57,67,85,0,0,0,1};
    const u8 iid[]={1,0xc0,11,169,151,232,151,232,85,228,158,71,0,0,0,1};
    assert(!RUN(effects,CreateFX,w_copy(m,cls,16),p,0,0));
    assert(!method(m,GET(p,8),0,w_copy(m,iid,16),p+8));s->fx=GET(p+8,8);
    method(m,s->fx,4,p,8);assert(GET(p,4)==6 && GET(p+4,4)==1000);
    u64 fx=GET(p+8,8)-8;
    u16 bus[]={3,1,48000,0,60928,2,4,32,0};
    PUT(p,8,w_copy(m,bus,sizeof bus));PUT(p+8,4,8);
    ARG(4,p);
    m->cpu.rip=GET(GET(fx,8)+8*8,8);
    assert(!call(m,w_effects,"@dispatch",fx,1,p,1));
    PUT(p,8,p+64);PUT(p+8,4,1);PUT(p+12,4,2);
    PUT(p+16,8,p+80);PUT(p+64,4,0x40000000);PUT(p+68,4,0x3f800000);
    ARG(4,p+16);ARG(5,1);
    m->cpu.rip=GET(GET(fx,8)+10*8,8);
    assert(!call(m,w_effects,"@dispatch",fx,1,p,1));
    assert(GET(p+80,4)==0x3f800000 && GET(p+84,4)<0x3f800000);
    m->cpu.rip=BASE;
    memset(M(p,512),0,512);
    float speed=343,one=1;
    memcpy(&m->cpu.ymm[1],&speed,4);
    assert(!RUN(spatial,X3DAudioInitialize,3,0,p,0));
    u64 listener=p+32,emitter=p+96,dsp=p+256;
    memcpy(M(emitter+32,4),&one,4);PUT(emitter+64,4,1);
    PUT(dsp,8,p+400);PUT(dsp+16,4,1);PUT(dsp+20,4,2);ARG(4,dsp);
    RUN(spatial,X3DAudioCalculate,p,listener,emitter,33);
    assert(GET(dsp+44,4)==0x3f800000 && GET(p+400,4)==GET(p+404,4) && GET(p+400,4));
}
static void system_test(Machine *m,Saved *s,u64 p)
{
    assert(!RUN(winrt,RoInitialize,1,0,0,0));
    assert(RUN(core,CoInitializeEx,0,2,0,0)==0x80010106);
    assert(!RUN(winrt,CoGetApartmentType,p,p+4,0,0) && GET(p,4)==1);
    u64 text=W("X\0Y");
    assert(!RUN(winrt,WindowsCreateStringReference,text,3,p+16,p));
    assert(!RUN(winrt,WindowsDuplicateString,GET(p,8),p+8,0,0));s->string=GET(p+8,8);
    assert(!RUN(winrt,WindowsCompareStringOrdinal,GET(p,8),s->string,p+64,0) && !GET(p+64,4));
    PUT(text,2,'Z');
    assert(GET(RUN(winrt,WindowsGetStringRawBuffer,s->string,p+64,0,0),2)=='X' && GET(p+64,4)==3);
    assert(RUN(winrt,WindowsDeleteString,1,0,0,0)==0x80070057);
    assert(RUN(winrt,RoActivateInstance,s->string,p+8,0,0)==0x80040154 && !GET(p+8,8));
    PUT(p+96,2,31);PUT(p+104,8,W("Value"));
    assert(!RUN(winrt,PropVariantCopy,p+128,p+96,0,0));
    assert(GET(p+136,8)!=GET(p+104,8) && !wcscmp(w_wide(m,GET(p+136,8)),L"Value"));
    assert(!RUN(audio,PropVariantClear,p+128,0,0,0));
    assert(RUN(debug_info,ImageNtHeader,BASE,0,0,0)==BASE+128);
    assert(RUN(core,SymSetOptions,0x10,0,0,0)==16 && RUN(debug_info,SymGetOptions,0,0,0,0)==16);
    assert(RUN(debug_info,SymInitializeW,BAD64,0,1,0));
    PUT(p+128,4,4);assert(!RUN(debug_info,SymGetModuleInfoW64,BAD64,BASE,p+128,0) && E()==87);
    ARG(4,0);ARG(5,0);ARG(6,0);
    u64 set=RUN(debug_info,SetupDiGetClassDevsExW,0,0,0,4);
    assert(set!=BAD64 && RUN(core,SetupDiDestroyDeviceInfoList,set,0,0,0));
    ARG(7,p);ARG(8,p+8);ARG(9,p+16);
    assert(RUN(interop,D3D11On12CreateDevice,1,0,0,0)==0x887a0004 && !GET(p,8) && !GET(p+8,8));
    assert(RUN(debug_layer,DXGIGetDebugInterface1,0,p,p+8,0)==0x887a002d && !GET(p+8,8));
    assert(RUN(vendor,xellGetSleepMode,0,p,0,0)==UINT32_MAX);
    assert(RUN(vendor,xefgSwapChainGetProperties,0,p,0,0)==UINT32_MAX);
    assert(!RUN(diagnostics,D3DPERF_BeginEvent,0,0,0,0));
    ARG(4,p);assert(RUN(diagnostics,D3DDisassemble,0,0,0,0)==0x80070057 && !GET(p,8));
    const char hlsl[]="float4 main():SV_Target{return 1;}";
    ID3DBlob *code=NULL;
    assert(SUCCEEDED(D3DCompile(hlsl,sizeof hlsl-1,NULL,NULL,NULL,"main","ps_5_0",0,0,&code,NULL)));
    u64 n=ID3D10Blob_GetBufferSize(code),shader=w_copy(m,ID3D10Blob_GetBufferPointer(code),n);
    ID3D10Blob_Release(code);
    assert(!RUN(diagnostics,D3DDisassemble,shader,n,0,0));
    u64 blob=GET(p,8);
    assert(blob && method(m,blob,4,0,0)>10 && strstr(STR(method(m,blob,3,0,0)),"ps_5_0"));
    assert(!method(m,blob,2,0,0));
}
static void mutate(Machine *m,const Saved *s,u64 p)
{
    assert(!RUN(diagnostics,D3DPERF_EndEvent,0,0,0,0));
    assert(RUN(diagnostics,D3DPERF_EndEvent,0,0,0,0)==BAD64);
    assert(!RUN(winrt,WindowsDeleteString,s->string,0,0,0));
    assert(RUN(peripherals,ImmDestroyContext,s->ime,0,0,0));
    assert(!RUN(joysticks,SDL_HapticStopEffect,s->haptic,0,0,0));
    assert(m->d.rumble[0]==0xc000b);
    w_delay(m,101);
    assert(!m->d.rumble[0] && GET(s->event,4) && GET(p+200,8));
    u64 q=GET(p+200,8);
    assert(GET(q+4,4)==23 && GET(q+64,8) && GET(GET(q+32,8)+2,2)==0x5000);
    RUN(address_ex,FreeAddrInfoExW,q,0,0,0);
    assert(RUN(socket_ex,WSACloseEvent,s->event,0,0,0));
    assert(!RUN(socket_ex,WSAResetEvent,s->event,0,0,0));
    assert(!RUN(sockets,closesocket,s->socket,0,0,0));
    assert(!RUN(audio,waveOutReset,s->wave,0,0,0));
    PUT(p,4,4);assert(!RUN(audio,waveOutGetPosition,s->wave,p,12,0) && !GET(p+4,4));
    PUT(p,8,15);method(m,s->fx,3,p,8);PUT(p,8,0);method(m,s->fx,4,p,8);assert(GET(p,8)==15);
    assert(!method(m,s->fx-8,7,0,0));
    assert(!method(m,s->ds,2,0,0));
}
int main(void)
{
    Machine *m=&machine;
    image[0]='M';image[1]='Z';image[60]=128;image[128]='P';image[129]='E';
    assert(w_load(m,&program,image,BASE));
    m->steady=1;m->cpu.rsp-=256;
    Saved saved={0};
    u64 p=w_alloc(m,8192);
    controls(m,&saved,p+1024);audio_test(m,&saved,p+2048);system_test(m,&saved,p+3072);
    network(m,&saved,p);
    u32 n=w_size(m);u8 *before=malloc(n),*after=malloc(n);
    assert(before && after);
    w_snapshot(m,before,0);
    FILE *fp=fopen("devices.bin","wb");assert(fp && fwrite(before,1,n,fp)==n && !fclose(fp));
    for(int i=0;i<2;i++){
        mutate(m,&saved,p);
        assert(w_restore(m,before,n) && w_size(m)==n);
        w_snapshot(m,after,0);assert(!memcmp(before,after,n));
    }
    free(before);free(after);w_destroy(m);return 0;
}
