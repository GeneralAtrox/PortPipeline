/* Synthetic imports only. No external modules, game code or host input. */
#ifdef W64_VAMPIRE_SURVIVORS
#include "present.h"
#include <d3d12.h>
#endif
#include "w64.h"
#include "base.h"
u32 host_pads_read(HostPad pad[HOST_PADS]){pad[0].buttons=HOST_PAD_A;return 1;}
void host_pad_right_stick(u32 j,s8 *x,s8 *y){(void)j;*x=*y=0;}
#include <windows.h>
#include <tlhelp32.h>
#include <assert.h>
#include <math.h>

#define BASE 0x140000000ull
#define N(x) w_copy(m,x,sizeof(x))
#define W(x) w_copy(m,L##x,sizeof(L##x))
#define ARG(j,v) PUT(m->cpu.rsp+8+8*(j),8,v)
#define RUN(f,n,a,b,c,d) call(m,w_##f,#n,a,b,c,d)
#define LAST GET(m->d.scratch+48,4)
static Machine machine;
static u8 image[0x6000];
static const WSection sections[]={{0x1000,sizeof image,0xc0000040}};
static const u32 callbacks[]={0};
static const WExport exports[]={{"Initialize",0,0x1000},{0}};
static const WModule modules[]={
    {.name="demo.exe",.length=0x2000,.callbacks=callbacks,.exports=exports},
    {.name="GameAssembly.dll",.offset=0x2000,.length=0x2000,.callbacks=callbacks,.exports=exports},
    {.name="mono.dll",.offset=0x4000,.length=0x2000,.callbacks=callbacks,.exports=exports}
};
static const WDynamic late[]={
    {"kernel32.dll","FlsGetValue2",w_platform},
    {"api-ms-win-core-synch-l1-2-0.dll","WakeByAddressAll",w_threads},
    {"d3d11.dll","D3D11CreateDevice",w_core},
    {"dxgi.dll","CreateDXGIFactory",w_ui},
    {"d3d12.dll","D3D12CreateDevice",w_ui},
    {"xinput1_4.dll","XInputGetState",w_ui},{0}
};
static const WImport imports[]={{0x1200,"glVertexPointer",w_opengl},{0x1208,"__mb_cur_max",w_core}};
static X64_PART fired(X64Cpu *cpu)
{
    Machine *m=cpu->context;
    assert(cpu->rcx && cpu->r8==GET(cpu->rdx,8));
    PUT(cpu->rdx+8,8,GET(cpu->rdx+8,8)+1);
    PUT(cpu->rdx+16,8,cpu->r9);
    cpu->rip=xpop(cpu,8);
}
static u64 call(Machine *m,Service service,const char *name,u64 a,u64 b,u64 c,u64 d)
{
    m->cpu.rcx=a;m->cpu.rdx=b;m->cpu.r8=c;m->cpu.r9=d;
    return service(m,name);
}
static void gl_setup(Machine *m);
static X64_PART mono_init(X64Cpu *cpu)
{
    cpu->rsp-=128;
    gl_setup(cpu->context);
    cpu->rsp+=128;
    cpu->rax=1;cpu->rip=xpop(cpu,8);
}
static X64_PART pause_main(X64Cpu *cpu)
{
    Machine *m=cpu->context;
    u64 buf=cpu->rcx;
    assert(RUN(core,DuplicateHandle,BAD64,BAD64-1,BAD64,buf+8));
    assert(GET(buf+8,8)==m->d.jobs[m->working-1].handle);
    assert(!RUN(core,SuspendThread,GET(buf,8),0,0,0));
    cpu->rcx=buf;cpu->rip=BASE+0x1140;
}
static X64_PART scan_main(X64Cpu *cpu)
{
    Machine *m=cpu->context;
    u64 buf=cpu->rcx,main_handle=GET(buf,8);
    PUT(buf+64,4,CONTEXT_CONTROL|CONTEXT_INTEGER);
    assert(RUN(core,GetThreadContext,main_handle,buf+16,0,0));
    assert(RUN(core,ResumeThread,main_handle,0,0,0)==1);
    cpu->rax=RUN(core,_endthreadex,123,0,0,0);
    assert(m->yielded==2);
}
static const WEntry code[]={{BASE+0x1100,fired},{BASE+0x1120,pause_main},
    {BASE+0x1140,scan_main},{BASE+0x5000,mono_init}};
static const WProgram demo={.base=BASE,.code=code,.ncode=4,.imports=imports,.count=2,.length=sizeof image,.sections=sections,.nsec=1,
    .modules=modules,.nmod=3,.late=late,.arena_mib=32};

#include "w64_redist.h"
#include "w64_first_boot.h"
#include "w64_desktop_probes.h"
static void late_probes(Machine *m)
{
    static const WDynamic calls[]={
#include "late.inc"
        {0}
    };
    WProgram p=demo;
    p.late=calls;
    assert(w_load(m,&p,image,BASE));m->cpu.rsp-=256;
    assert(m->dx_service==w_d3d11);
    u64 buf=w_alloc(m,128);
    for(u32 i=0;calls[i].dll;i++){
        const WDynamic *s=calls+i;
        u64 lib=RUN(core,LoadLibraryA,w_copy(m,s->dll,strlen(s->dll)+1),0,0,0);
        u64 proc=RUN(core,GetProcAddress,lib,w_copy(m,s->name,strlen(s->name)+1),0,0);
        assert(lib && proc==LATE64+8ull*i);
        if(!strcmp(s->name,"XInputGetState")){
            assert(!w_call(m,proc,0,buf,0,0) && GET(buf+4,2)==0x1000);
        }else if(!strcmp(s->name,"GetActiveProcessorGroupCount")) assert(w_call(m,proc,0,0,0,0)==1);
        else if(!strcmp(s->name,"GetLogicalProcessorInformation")){
            PUT(buf,4,0);
            assert(!w_call(m,proc,0,buf,0,0) && LAST==122 && GET(buf,4));
        }
    }
    w_destroy(m);
}
static u64 contracts(Machine *m,u64 buf)
{
    u64 col=BASE+0x1400,vt=BASE+0x1500;
    PUT(vt-8,8,col);PUT(col,4,1);PUT(col+4,4,12);PUT(col+8,4,4);PUT(col+20,4,0x1400);
    PUT(buf+32,8,vt);PUT(buf+28,4,4);
    assert(RUN(vcruntime,__RTCastToVoid,buf+32,0,0,0)==buf+16);
    assert(!RUN(vcruntime,__RTCastToVoid,0,0,0,0));
    assert(!RUN(vcruntime,__RTCastToVoid,1,0,0,0));
    PUT(col+20,4,0);assert(!RUN(vcruntime,__RTCastToVoid,buf+32,0,0,0));
    static const u32 voice[]={0xdef00002,0x47ed9c6d,0xda4df1aa,0x035c2b8f};
    assert(!RUN(effects,GetDeviceID,N(voice),buf,0,0) && GET(buf,4)==0xdef00000);
    assert(RUN(effects,GetDeviceID,0,buf,0,0)==0x80070057u);
    assert(!RUN(identity,CredReadW,0,0,0,buf) && LAST==1168);
    assert(RUN(identity,AcquireCredentialsHandleA,0,0,0,0)==0x8009030eu);
    assert(!RUN(providers,CryptMsgGetParam,0,0,0,0) && LAST==6);
    assert(RUN(nt_file,NtCreateFile,0,0,0,buf)==0xc00000bbu && GET(buf,4)==0xc00000bbu);
    assert(RUN(core,lstrcmpiW,W("Test"),W("TEST"),0,0)==0);
    u64 text=N("AbC");
    assert(!RUN(ucrt,_o__strlwr_s,text,4,0,0) && !strcmp(STR(text),"abc"));
    assert(RUN(ucrt,_o__atoi64,N("-9876543210"),0,0,0)==(u64)-9876543210ll);
    assert(RUN(ucrt,_o_atoi,N("321"),0,0,0)==321);
    assert(!RUN(ucrt,_o_strcpy_s,buf,8,text,0));
    assert(!RUN(ucrt,_o_strncat_s,buf,8,text,2) && !strcmp(STR(buf),"abcab"));
    ARG(4,W("leaf"));ARG(5,W("dat"));
    assert(!RUN(ucrt,_o__wmakepath_s,buf,64,W("C"),W("dir")));
    assert(!wcscmp(w_wide(m,buf),L"C:dir\\leaf.dat"));
    double x=-2.5;memcpy(m->cpu.ymm,&x,8);
    assert(RUN(ucrt,llround,0,0,0,0)==(u64)-3);
    PUT(buf,4,0x3f800000);assert((s32)RUN(ucrt,_fdtest,buf,0,0,0)==FP_NORMAL);
    assert(!RUN(ucrt,_ftime64,buf,0,0,0) && GET(buf,8)>=1700000000);
    assert(!RUN(event_log,EventRegister,buf,0,0,buf+16));
    u64 handle=GET(buf+16,8);
    ARG(4,0);assert(handle && !RUN(event_log,EventWriteTransfer,handle,buf,0,0));
    assert(!RUN(event_log,EventActivityIdControl,3,buf,0,0));
    assert(!RUN(event_log,EventActivityIdControl,2,buf,0,0));
    return handle;
}
static void probes(Machine *m)
{
    assert(m->dx_service==w_core && m->dx12_service==w_ui);
    u64 h=RUN(core,LoadLibraryW,W("G:\\GameAssembly"),0,0,0);
    assert(h==BASE+0x2000 && RUN(core,GetProcAddress,h,N("Initialize"),0,0)==h+0x1000);
    assert(!RUN(core,GetProcAddress,h,N("Unknown"),0,0) && LAST==127);
    assert(!RUN(core,LoadLibraryA,N("unknown"),0,0,0) && LAST==126);
    h=RUN(winapi,LoadLibraryExW,W("KERNEL32"),0,0,0);
    assert(h && !RUN(core,GetProcAddress,h,N("flsGetValue2"),0,0) && LAST==127);
    u64 key=RUN(platform,FlsAlloc,0,0,0,0);
    assert(key && RUN(platform,FlsSetValue,key,1234,0,0));
    u64 get=RUN(core,GetProcAddress,h,N("FlsGetValue2"),0,0);
    assert(get==LATE64 && w_call(m,get,key,0,0,0)==1234 && LAST==127);
    assert(RUN(platform,FlsFree,key,0,0,0));
    h=w_module(m,N("api-ms-win-core-synch-l1-2-0"));
    assert(w_lookup(m,h,N("WakeByAddressAll"))==LATE64+8);
    h=w_module(m,N("D3D12.dll"));
    assert(w_lookup(m,h,101)==LATE64+32 && !w_lookup(m,h,99));
    h=w_module(m,N("Xinput1_4"));
    assert(w_lookup(m,h,2)==LATE64+40 && !w_lookup(m,h,3));
    m->audio_service=w_audio;
    h=w_module(m,N("Avrt"));
    assert(h && RUN(core,GetProcAddress,h,N("AvSetMmThreadCharacteristicsA"),0,0));
}
static void crt(Machine *m,u64 buf)
{
    u64 s=N("A\xe2\x82\xac");
    PUT(buf,8,s);
    assert(RUN(ucrt,mbsrtowcs,0,buf,0,0)==2 && GET(buf,8)==s);
    assert(RUN(ucrt,mbsrtowcs,buf+8,buf,1,0)==1 && GET(buf,8)==s+1);
    assert(RUN(ucrt,mbsrtowcs,buf+8,buf,2,0)==1 && !GET(buf,8) && GET(buf+8,2)==0x20ac);
    ARG(4,0);PUT(buf+32,4,0xabc);
    assert(RUN(ucrt,wcrtomb_s,buf,buf+32,2,0x20ac)==34 && GET(buf+32,4)==0xabc);
    assert(!RUN(ucrt,wcrtomb_s,buf,buf+32,3,0x20ac) && GET(buf,4)==3);
    assert(!memcmp(R(buf+32,3),R(s+1,3),3));
    assert(RUN(ucrt,_strtoi64_l,N("-42!"),buf,10,0)==(u64)-42 && GET(GET(buf,8),1)=='!');
    assert(RUN(ucrt,wcstoull,W("18446744073709551615"),0,10,0)==BAD64);
    assert(RUN(ucrt,_iswalpha_l,'Q',0,0,0) && RUN(ucrt,_tolower_l,'F',0,0,0)=='f');
    assert(!RUN(ucrt,_memicmp,N("ABC"),N("aBc"),3,0));
    assert(RUN(ucrt,_wcsxfrm_l,buf,W("text"),5,0)==4 && !wcscmp(w_wide(m,buf),L"text"));
    m->cpu.ymm[0].d[0]=0x40000000;m->cpu.ymm[1].d[0]=0x40400000;m->cpu.ymm[2].d[0]=0x3f800000;
    RUN(ucrt,fmaf,0,0,0,0);assert(m->cpu.ymm[0].d[0]==0x40e00000);
    assert(RUN(ucrt,llrintf,0,0,0,0)==7);
    double x=7,y=2;
    memcpy(m->cpu.ymm,&x,8);memcpy(m->cpu.ymm+1,&y,8);
    RUN(ucrt,remquo,0,0,buf,0);assert(w_double(m,0)==-1 && GET(buf,4)==4);
    assert(RUN(ucrt,_setmaxstdio,65,0,0,0)==BAD64 && RUN(ucrt,_setmaxstdio,16,0,0,0)==16);
    assert(RUN(ucrt,fgetwc,123,0,0,0)==65535);
    assert(!RUN(ucrt,__intrinsic_setjmpex,buf,0x123,0,0) && GET(buf,8)==0x123);
}
static u64 system_calls(Machine *m,u64 buf)
{
    assert(RUN(process_info,GetUserDefaultLangID,0,0,0,0)==0x409);
    assert(RUN(process_info,SetConsoleCP,65001,0,0,0));
    assert(!RUN(process_info,GetConsoleProcessList,buf,0,0,0));
    u64 snap=RUN(core,CreateToolhelp32Snapshot,8,1,0,0);
    PUT(buf,4,4);assert(!RUN(process_info,Module32FirstW,snap,buf,0,0));
    PUT(buf,4,sizeof(MODULEENTRY32W));
    assert(RUN(process_info,Module32FirstW,snap,buf,0,0));
    assert(GET(buf+offsetof(MODULEENTRY32W,modBaseAddr),8)==BASE);
    assert(RUN(process_info,Module32NextW,snap,buf,0,0));
    assert(GET(buf+offsetof(MODULEENTRY32W,modBaseAddr),8)==BASE+0x2000);
    assert(RUN(core,CloseHandle,snap,0,0,0) && !RUN(process_info,Module32NextW,snap,buf,0,0));
    assert(!RUN(providers,CryptVerifySignatureA,1,buf,4,2));
    ARG(4,buf);u64 text=N("ABC");
    assert(RUN(providers,CryptBinaryToStringA,text,3,0x40000001,0) && GET(buf,4)==5);
    PUT(buf,4,4);PUT(buf+8,1,42);
    assert(!RUN(providers,CryptBinaryToStringA,text,3,0x40000001,buf+8) && GET(buf+8,1)==42);
    assert(RUN(providers,CryptBinaryToStringA,text,3,0x40000001,buf+8) && !strcmp(STR(buf+8),"QUJD"));
    assert(RUN(nt_file,NtQueryInformationFile,123,buf,buf+16,24)==0xc0000008u);
    assert(RUN(nt_file,RtlNtStatusToDosError,GET(buf,4),0,0,0)==6);
    assert(!RUN(winmm,midiInGetNumDevs,0,0,0,0));
    assert(RUN(winmm,midiInOpen,buf,0,0,0)==2 && !GET(buf,8));
    assert(RUN(winmm,midiInStart,123,0,0,0)==5);
    PUT(buf,4,0x88888888);
    assert(!RUN(winmm,midiInGetErrorTextA,5,buf,3,0) && GET(buf+2,2)==0x8800);
    assert(RUN(net,inet_addr,N("127.0.0.1"),0,0,0)==0x0100007f);
    assert(RUN(net,send,0,buf,1,0)==BAD64 && LAST==10038);
    u64 bstr=RUN(automation,SysAllocString,W("AB"),0,0,0);
    assert(bstr && GET(bstr-4,4)==4);
    RUN(automation,SysFreeString,bstr+2,0,0,0);
    assert(RUN(automation,VariantClear,0,0,0,0)==0x80070057u);
    RUN(automation,VariantInit,buf,0,0,0);assert(!GET(buf,2));
    PUT(buf,2,8);PUT(buf+8,8,bstr);assert(!RUN(automation,VariantClear,buf,0,0,0));
    assert(RUN(dialogs,GetMenuItemCount,123,0,0,0)==UINT_MAX);
    u64 menu=RUN(dialogs,CreatePopupMenu,0,0,0,0);
    memset(M(buf,128),0,128);PUT(buf,4,80);PUT(buf+16,4,42);
    assert(RUN(dialogs,InsertMenuItemW,menu,0,1,buf));
    static const int tri[]={0,0,16,0,0,16};
    u64 r=RUN(drawing,CreatePolygonRgn,N(tri),3,1,0);
    assert(r && RUN(drawing,PtInRegion,r,1,1,0) && !RUN(drawing,PtInRegion,r,12,12,0));
    assert(RUN(drawing,DeleteObject,r,0,0,0));
    PUT(buf+36,2,12);
    assert((s32)RUN(display_config,ChangeDisplaySettingsA,buf,0,0,0)==DISP_CHANGE_BADPARAM);
    return menu;
}
static void gl_setup(Machine *m)
{
    m->gl_service=w_opengl;
    ARG(4,24);assert(RUN(opengl,SDL_CreateWindow,0,0,0,32));
    assert(RUN(opengl,SetPixelFormat,1,1,0,0));
    u64 pfd=w_alloc(m,64);
    assert(RUN(opengl,DescribePixelFormat,1,1,40,pfd));
    assert(GET(pfd+9,1)==32 && GET(pfd+23,1)==24 && GET(pfd+24,1)==8);
    u64 ctx=RUN(opengl,wglCreateContext,1,0,0,0);
    assert(ctx && RUN(opengl,wglMakeCurrent,1,ctx,0,0));
    u64 gl=RUN(core,LoadLibraryA,N("opengl32"),0,0,0);
    u64 current=RUN(core,GetProcAddress,gl,N("wglGetCurrentContext"),0,0);
    assert(gl && current && w_call(m,current,0,0,0,0)==ctx);
    u64 ext=RUN(opengl,wglGetProcAddress,N("wglGetExtensionsStringARB"),0,0,0);
    assert(ext && strstr(STR(w_call(m,ext,1,0,0,0)),"WGL_ARB_pixel_format"));
    assert(RUN(opengl,wglGetProcAddress,N("wglGetPixelFormatAttribivARB"),0,0,0));
    PUT(pfd,4,0x2022);PUT(pfd+4,4,0x2023);
    ARG(4,pfd);ARG(5,pfd+8);
    assert(RUN(opengl,wglGetPixelFormatAttribivARB,1,1,0,2));
    assert(GET(pfd+8,4)==24 && GET(pfd+12,4)==8);
    assert(RUN(opengl,wglChoosePixelFormatARB,1,0,0,1) && GET(pfd,4)==1 && GET(pfd+8,4)==1);
    assert(RUN(opengl,wglSwapIntervalEXT,0,0,0,0) && !RUN(opengl,wglGetSwapIntervalEXT,0,0,0,0));
    assert(RUN(opengl,glGetString,0x1f02,0,0,0));
    RUN(opengl,glGetIntegerv,0x0ba2,pfd,0,0);
    assert(GET(pfd+8,4)==32 && GET(pfd+12,4)==24);
    assert(!RUN(opengl,wglShareLists,ctx,ctx+1,0,0));
    assert(RUN(opengl,wglGetProcAddress,N("glVertexPointer"),0,0,0));
    static const float points[]={-1,-1,1,-1,0,1};
    RUN(opengl,glGenTextures,2,m->d.brk-4,0,0);
    RUN(opengl,glGetTexParameteriv,0x0de1,0x1004,m->d.brk-4,0);
    m->cpu.ymm[1].d[0]=0x3f000000;
    RUN(opengl,glAlphaFunc,0x0204,0,0,0);
    for(int i=0;i<4;i++) m->cpu.ymm[i].q[0]=i&1?0x3ff0000000000000ull:0;
    ARG(4,0);ARG(5,0x3ff0000000000000ull);
    RUN(opengl,glOrtho,0,0,0,0);
    RUN(opengl,glGetFloatv,0x0ba6,pfd,0,0);
    assert(GET(pfd,4)==0x40000000);
    RUN(opengl,glLoadIdentity,0,0,0,0);
    RUN(opengl,glEnable,0x0be2,0,0,0);
    RUN(opengl,glVertexPointer,2,0x1406,0,N(points));
    RUN(opengl,glEnableClientState,0x8074,0,0,0);
}
#ifdef W64_VAMPIRE_SURVIVORS
GfxState g_gfx;
int g_work_on;
u64 g_work_now[WC_N];
static int locked;
void gfx_lock(void){assert(!locked);locked=1;}
void gfx_unlock(void){assert(locked);locked=0;}

#include "w64_unity.h"
static void mixed_factory(Machine *m)
{
    assert(SUCCEEDED(D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_WARP,NULL,0,NULL,0,
           D3D11_SDK_VERSION,&g_gfx.dev,NULL,&g_gfx.ctx)));
    unity_boot(m);
    u64 out=w_alloc(m,32),iid=w_copy(m,&IID_IDXGIFactory,sizeof(GUID));
    ARG(4,0);ARG(5,0);ARG(6,D3D11_SDK_VERSION);
    ARG(7,0);ARG(8,out);ARG(9,0);
    assert(RUN(d3d11,D3D11CreateDevice,0,D3D_DRIVER_TYPE_WARP,0,0)==S_FALSE && GET(out,4)>=0xb000);
    assert(!m->gpu && !GET(m->d.scratch+80,8));
    u64 device_iid=w_copy(m,&IID_ID3D12Device,sizeof(GUID));
    assert(RUN(d3d12,D3D12CreateDevice,0,0xb000,device_iid,0)==S_FALSE);
    assert(RUN(d3d12,D3D12CreateDevice,0,0xb000,iid,0)==0x80004002u);
    assert(!m->gpu && !GET(m->d.scratch+88,8));
    assert(!RUN(d3d12,CreateDXGIFactory,iid,out,0,0) && GET(out,8));
    assert(GET(m->d.scratch+80,8) && !GET(m->d.scratch+88,8));
    ARG(4,0);ARG(5,0);ARG(6,D3D11_SDK_VERSION);
    ARG(7,out+8);ARG(8,out+16);ARG(9,out+24);
    ARG(4,out);ARG(5,1);
    assert(RUN(d3d11,D3D11CreateDevice,0,D3D_DRIVER_TYPE_WARP,0,0)==0x80070057u);
    PUT(out+16,4,0xb000);ARG(4,out+16);
    assert(!RUN(d3d11,D3D11CreateDevice,0,D3D_DRIVER_TYPE_WARP,0,0));
    assert(GET(out+8,8) && GET(out+16,4) && GET(out+24,8));
    assert(RUN(d3d12,D3D12CreateDevice,0,0,0,0)==0x887a0004u);
    unity_frame(m,GET(out,8),GET(out+8,8),GET(out+24,8));
    w_destroy(m);
    ID3D11DeviceContext_Release(g_gfx.ctx);ID3D11Device_Release(g_gfx.dev);
}
#endif
int main(void)
{
    Machine *m=&machine;
#ifdef W64_VAMPIRE_SURVIVORS
    late_probes(m);mixed_factory(m);
#endif
    assert(w_load(m,&demo,image,BASE));m->cpu.rsp-=256;
    u64 buf=w_alloc(m,2048);
    probes(m);crt(m,buf);
    text_and_time(m,buf);
    desktop_boot(m,buf);
    native_probes(m,buf);
    u64 archive=resource_boot(m,buf);
    u64 menu=system_calls(m,buf);
    u64 mono=RUN(core,LoadLibraryW,W("G:\\Data\\Mono\\mono.dll"),0,0,0);
    u64 init=RUN(core,GetProcAddress,mono,N("Initialize"),0,0);
    assert(mono==BASE+0x4000 && init==mono+0x1000 && w_call(m,init,0,0,0,0)==1);
    assert(RUN(core,DuplicateHandle,BAD64,BAD64-1,BAD64,buf));
    u64 gc=w_spawn(m,BASE+0x1120,buf);
    m->cpu.r12=987;
    w_schedule(m,1);
    assert(gc && GET(gc,4) && GET(buf+16+152,8)==m->cpu.rsp && GET(buf+16+216,8)==987);
    assert(!m->parked_main && !m->main_suspend && !m->stopped);
    assert(RUN(winapi,GetExitCodeThread,gc,buf,0,0) && GET(buf,4)==123);
    u64 event=contracts(m,buf);
    u64 state=redist(m);
    u64 display=w_alloc(m,1536);
    Playback playback=audio_boot(m,buf+512,200000);
    u32 size=w_size(m);
    u8 *before=malloc(size),*after=malloc(size);
    assert(before && after && w_checkpoint(m,before,0));
    FILE *f=fopen("state.bin","wb");
    assert(f && fwrite(before,1,size,f)==size && !fclose(f));
    for(int j=0;j<3;j++){
        restore_boot(m,&playback,archive,buf+512);
        /* Run the independent pool deadlines from the same clock origin. */
        assert(w_restore(m,before,size));
        check_desktop_restore(m,display);
        exercise_pool(m,state);
        assert(!RUN(event_log,EventUnregister,event,0,0,0));
        assert(RUN(event_log,EventUnregister,event,0,0,0)==6);
        assert(!RUN(event_log,EventActivityIdControl,5,buf+16,0,0));
        assert(!memcmp(R(buf,16),R(buf+16,16),16));
        assert(RUN(ucrt,_getmaxstdio,0,0,0,0)==16 && RUN(ucrt,_setmaxstdio,32,0,0,0)==32);
        assert(RUN(process_info,GetConsoleCP,0,0,0,0)==65001 && RUN(process_info,SetConsoleCP,437,0,0,0));
        assert(RUN(dialogs,GetMenuItemCount,menu,0,0,0)==1 && RUN(dialogs,RemoveMenu,menu,42,0,0));
        assert(!RUN(opengl,wglGetSwapIntervalEXT,0,0,0,0));
        assert(RUN(opengl,wglSwapIntervalEXT,1,0,0,0));
        assert(RUN(opengl,glIsEnabled,0x0be2,0,0,0));
        RUN(opengl,glDisable,0x0be2,0,0,0);
        assert(!RUN(opengl,glIsEnabled,0x0be2,0,0,0));
        RUN(opengl,glDrawArrays,4,0,3,0);assert(m->d.draws==1);
        RUN(opengl,glDisableClientState,0x8074,0,0,0);
        assert(w_restore(m,before,size) && w_size(m)==size);
        assert(w_checkpoint(m,after,0) && !memcmp(before,after,size));
    }
    free(before);free(after);
    RUN(core,FatalAppExitA,0,0,0,0);assert(m->stopped);
    w_destroy(m);
    wasapi_replay(m);
    shared_replay(m);
    return 0;
}
