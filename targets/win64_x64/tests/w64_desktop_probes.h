/* Native desktop contracts. The guest does not change a real display or open a socket. */
static void native_probes(Machine *m,u64 p)
{
    assert(GET(GET(BASE+0x1208,8),4)==4);
    PUT(p,8,0);PUT(p+8,8,0);
    assert(!RUN(core,__dllonexit,BASE+0x1100,p,p+8,0));
    u64 list=w_alloc(m,16);
    PUT(p,8,list);PUT(p+8,8,list);
    for(u64 j=1;j<=3;j++){
        u64 cb=BASE+0x1100+16*j;
        assert(RUN(core,__dllonexit,cb,p,p+8,0)==cb);
        assert(GET(p+8,8)==GET(p,8)+8*j);
    }
    for(u64 j=1;j<=3;j++) assert(GET(GET(p,8)+8*(j-1),8)==BASE+0x1100+16*j);
    w_free(m,GET(p,8));
    assert(!RUN(core,GetModuleHandleExW,0,W("mscoree.dll"),p,0));
    PUT(p,4,284);
    assert(!RUN(core,RtlGetVersion,p,0,0,0) && GET(p+4,4)==10 && GET(p+12,4)==19045);
    assert(!RUN(display_config,SetProcessDpiAwarenessContext,7,0,0,0) && LAST==87);
    assert(RUN(display_config,SetProcessDpiAwarenessContext,BAD64-3,0,0,0));
    assert(!RUN(display_config,SetProcessDpiAwarenessContext,BAD64,0,0,0) && LAST==5);
    assert(!RUN(display_config,GetProcessDpiAwareness,0,p,0,0) && GET(p,4)==2);
    memset(M(p,32),0,32);
    assert(RUN(ui,IsRectEmpty,p,0,0,0));
    PUT(p+8,8,0x100000001ull);
    assert(!RUN(ui,IsRectEmpty,p,0,0,0));
    ARG(4,32);ARG(5,p);ARG(6,p+16);
    u64 icon=RUN(dialogs,CreateIcon,0,2,2,1);
    assert(icon && RUN(core,DestroyIcon,icon,0,0,0) && !RUN(core,DestroyIcon,icon,0,0,0));
    assert(!RUN(winapi,ExtractIconExW,W("missing.exe"),0,p,0));
    PUT(p,2,0);
    assert(RUN(winapi,lstrcatW,p,W("hello"),0,0)==p && !wcscmp(w_wide(m,p),L"hello"));
    ARG(4,p+64);PUT(p+64,4,4);
    u64 addr=N("127.0.0.1:80");
    assert(RUN(address_ex,WSAStringToAddressA,addr,2,0,p)==BAD64 && GET(p+64,4)==16);
    assert(!RUN(address_ex,WSAStringToAddressA,addr,2,0,p) && GET(p+2,2)==0x5000);
    assert(GET(p+4,4)==0x0100007f);
    assert(!RUN(audio,waveOutGetErrorTextW,32,p,4,0) && !wcscmp(w_wide(m,p),L"Uns"));
    assert(RUN(ui,GetDeviceGammaRamp,1,p,0,0) && GET(p+510,2)==65535);
    PUT(p,2,73);assert(RUN(ui,SetDeviceGammaRamp,1,p,0,0));
    assert(RUN(input,XInputGetKeystroke,0,0,p,0)==4306);
    ARG(4,p+8);assert(!RUN(input,XInputGetAudioDeviceIds,0,0,p,0) && !GET(p,4) && !GET(p+8,4));
    assert(!RUN(input,XInputGetDSoundAudioDeviceGuids,0,p,p+16,0) && !GET(p+24,8));
}

static void check_desktop_restore(Machine *m,u64 p)
{
    assert(RUN(ui,GetDeviceGammaRamp,1,p,0,0) && GET(p,2)==73);
    PUT(p,2,0);assert(RUN(ui,SetDeviceGammaRamp,1,p,0,0));
    RUN(opengl,glGetIntegerv,0x0bc1,p,0,0);
    assert(GET(p,4)==0x0204);
    RUN(opengl,glGetFloatv,0x0bc2,p,0,0);
    assert(GET(p,4)==0x3f000000);
    RUN(opengl,glAlphaFunc,0x0207,0,0,0);
}
