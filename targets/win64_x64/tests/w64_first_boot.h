/* Synthetic Win32 startup. Guest addresses only, even for callback handles. */
static void text_and_time(Machine *m,u64 p)
{
    u64 utf=N("\xf0\x9f\x8c\x8d"),bad=N("\xc0\x80");
    ARG(4,0);ARG(5,0);ARG(6,0);ARG(7,0);
    assert(RUN(core,MultiByteToWideChar,CP_UTF8,MB_ERR_INVALID_CHARS,utf,BAD64)==3);
    ARG(4,p);ARG(5,2);
    assert(!RUN(core,MultiByteToWideChar,CP_UTF8,0,utf,BAD64) && LAST==122);
    assert(RUN(core,MultiByteToWideChar,CP_UTF8,0,utf,4)==2 && GET(p,4)==0xdf0dd83c);
    assert(!RUN(core,MultiByteToWideChar,CP_UTF8,MB_ERR_INVALID_CHARS,bad,2) && LAST==1113);
    PUT(p,4,0xdf0dd83c);ARG(4,p+16);ARG(5,4);
    assert(!RUN(core,WideCharToMultiByte,CP_UTF8,WC_ERR_INVALID_CHARS,p,1) && LAST==1113);
    assert(RUN(core,WideCharToMultiByte,CP_UTF8,0,p,2)==4 && GET(p+16,4)==GET(utf,4));
    ARG(6,N("!"));ARG(7,p+32);
    assert(!RUN(core,WideCharToMultiByte,CP_UTF8,0,p,2) && LAST==87);
    PUT(p,2,0x4e00);
    assert(RUN(core,WideCharToMultiByte,CP_ACP,WC_NO_BEST_FIT_CHARS,p,1)==1);
    assert(GET(p+32,4)==1 && GET(p+16,1)=='!');
    ARG(4,p);ARG(5,2);
    assert(RUN(core,MultiByteToWideChar,0,0,N("\x80"),BAD64)==2 && GET(p,4)==0x20ac);
    assert(RUN(winapi,GetCPInfo,CP_ACP,p+16,0,0) && GET(p+16,4)==1);
    ARG(4,W("demo"));ARG(5,BAD64);
    u64 locale=W("en-US");
    assert(RUN(winapi,CompareStringEx,locale,NORM_IGNORECASE,W("Demo"),BAD64)==CSTR_EQUAL);
    assert(!RUN(winapi,CompareStringW,0x409,0x80000000,W("Demo"),BAD64) && LAST==1004);
    RUN(core,GetSystemInfo,p,0,0,0);
    assert(GET(p,2)==9 && GET(p+24,8)==3 && GET(p+32,4)==2 && GET(p+36,4)==PROCESSOR_AMD_X8664);
    assert(!RUN(platform,GetLogicalProcessorInformationEx,RelationNumaNode,0,p,0) && LAST==122);
    assert(RUN(platform,GetLogicalProcessorInformationEx,RelationNumaNode,p+8,p,0));
    SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX *row=(void *)R(p+8,GET(p,4));
    assert(row->NumaNode.GroupCount==1 && row->NumaNode.GroupMask.Mask==3);
    assert(RUN(winapi,GetExitCodeThread,BAD64-1,p,0,0) && GET(p,4)==STILL_ACTIVE);
    assert(!RUN(winapi,GetExitCodeThread,0,p,0,0) && LAST==6);
    WImport qpc={0,"QueryPerformanceCounter",w_core};
    assert(RUN(core,QueryPerformanceFrequency,p,0,0,0) && GET(p,8)==1000000);
    for(u32 j=0;j<1500;j++) assert(call(m,w_hot(&qpc),qpc.name,p,0,0,0));
    u64 previous=GET(p,8);
    w_delay(m,10);
    assert(RUN(core,QueryPerformanceCounter,p,0,0,0) && GET(p,8)==1000ull*m->d.ms && GET(p,8)>previous);
    RUN(winapi,GetSystemTimePreciseAsFileTime,p+8,0,0,0);
    assert(GET(p+8,8)==133444736000000000ull+10*(GET(p,8)+1));
    assert(RUN(scheduling,QueryUnbiasedInterruptTime,p+16,0,0,0) && GET(p+16,8)==10*(GET(p,8)+1));
    assert(RUN(ucrt,_timespec64_get,p+24,1,0,0) && GET(p+32,4)==(GET(p,8)+1)*1000);
    ARG(4,0);ARG(5,0);ARG(6,0);ARG(7,0);
}

static void desktop_boot(Machine *m,u64 p)
{
    u64 helper_name=W("Helper"),main_name=N("Render"),out=p+128;
    memset(M(p,256),0,256);
    PUT(p+8,8,BASE+0x1100);PUT(p+64,8,helper_name);
    u64 one=RUN(ui,RegisterClassW,p,0,0,0);
    assert(one && !RUN(ui,RegisterClassW,p,0,0,0) && LAST==1410);
    PUT(p,4,80);PUT(p+8,8,BASE+0x1120);PUT(p+64,8,main_name);
    u64 two=RUN(ui,RegisterClassExA,p,0,0,0);
    assert(two && two!=one && RUN(ui,GetClassInfoExW,0,helper_name,out,0)==one);
    assert(GET(out+8,8)==BASE+0x1100);
    ARG(4,0);ARG(5,0);ARG(6,32);ARG(7,24);ARG(8,0);
    u64 a=RUN(gdi,CreateWindowExW,0,one,0,0);
    u64 b=RUN(ui,CreateWindowExA,0,main_name,0,0);
    assert(a && b && a!=b && w_proc(&m->d,a)==BASE+0x1100 && w_proc(&m->d,b)==BASE+0x1120);
    assert(RUN(ui,IsGUIThread,0,0,0,0));
    assert(RUN(ui,GetClassNameW,b,out,4,0)==3 && !wcscmp(w_wide(m,out),L"Ren"));
    assert(!RUN(ui,GetClassNameW,0,out,4,0));
    assert(RUN(display_config,EnableNonClientDpiScaling,b,0,0,0));
    assert(RUN(display_config,FindWindowA,N("helper"),0,0,0)==a);
    assert(RUN(display_config,GetClassLongPtrW,b,(u32)GCLP_WNDPROC,0,0)==BASE+0x1120);
    assert(!RUN(ui,UnregisterClassW,helper_name,0,0,0) && LAST==1412);
    assert(RUN(ui,GetDpiForWindow,a,0,0,0)==96 && RUN(ui,GetDpiForWindow,b,0,0,0)==96);
    assert(RUN(core,MonitorFromWindow,a,0,0,0)==1 && !RUN(core,MonitorFromWindow,123,0,0,0));
    assert(!RUN(ui,MonitorFromPoint,(u32)-1,0,0,0) && RUN(ui,MonitorFromPoint,(u32)-1,2,0,0));
    PUT(out,4,104);
    assert(!RUN(ui,GetMonitorInfoW,2,out,0,0) && LAST==ERROR_INVALID_MONITOR_HANDLE);
    assert(RUN(ui,GetMonitorInfoW,1,out,0,0) && GET(out+36,4)==1);
    assert(RUN(gdi,GetDeviceCaps,1,VERTRES,0,0)==GET(out+16,4));
    assert(RUN(gdi,GetDeviceCaps,1,BITSPIXEL,0,0)==32);
    ARG(4,192);memset(M(out,16),0,16);
    assert(RUN(display_config,AdjustWindowRectExForDpi,out,WS_OVERLAPPEDWINDOW,0,0) && GET(out+8,4)==16);
    assert(RUN(ui,PostMessageW,a,WM_USER,7,8));
    assert(RUN(ui,PostMessageW,b,WM_USER,9,10));
    ARG(4,PM_REMOVE);
    assert(RUN(gdi,PeekMessageW,out,b,0,0) && GET(out,8)==b && GET(out+16,8)==9);
    assert(RUN(gdi,PeekMessageW,out,a,0,0) && GET(out,8)==a && GET(out+16,8)==7);
    RUN(gdi,PostQuitMessage,23,0,0,0);
    assert(!m->stopped && !RUN(ui,GetMessageW,out,a,WM_USER,WM_USER));
    assert(!GET(out,8) && GET(out+8,4)==WM_QUIT && GET(out+16,8)==23);
    PUT(out,4,1);
    assert(RUN(ui,GetRawInputDeviceList,p,out,16,0)==BAD64 && LAST==122 && GET(out,4)==2);
    assert(RUN(ui,GetRawInputDeviceList,p,out,16,0)==2);
    PUT(p,4,0x20001);PUT(p+4,4,RIDEV_REMOVE);PUT(p+8,8,b);
    assert(!RUN(ui,RegisterRawInputDevices,p,1,16,0) && LAST==87);
    PUT(p+4,4,RIDEV_INPUTSINK|RIDEV_NOLEGACY);PUT(p+8,8,a);
    assert(RUN(ui,RegisterRawInputDevices,p,1,16,0));
    m->d.dx=7;
    assert(!RUN(gdi,PeekMessageW,out,b,WM_INPUT,WM_INPUT));
    assert(RUN(gdi,PeekMessageW,out,a,WM_INPUT,WM_INPUT) && GET(out,8)==a);
    ARG(4,24);PUT(p+56,4,48);
    assert(RUN(ui,GetRawInputData,GET(out+24,8),RID_INPUT,p,p+56)==48 && GET(p+36,4)==7);
    u64 dc1=RUN(gdi,GetDC,a,0,0,0),dc2=RUN(gdi,GetDC,b,0,0,0);
    assert(dc1!=dc2 && RUN(dialogs,GetDCEx,b,0,0,0)==dc2);
    assert(RUN(opengl,SetPixelFormat,dc1,1,0,0) && RUN(opengl,SetPixelFormat,dc2,1,0,0));
    assert(!RUN(opengl,SetPixelFormat,dc1,1,0,0));
    u64 ctx=RUN(opengl,wglCreateContext,dc1,0,0,0);
    assert(ctx && RUN(opengl,wglMakeCurrent,dc2,ctx,0,0));
    assert(RUN(opengl,wglGetCurrentDC,0,0,0,0)==dc2 && m->d.width==32 && m->d.height==24);
    assert(RUN(opengl,wglMakeCurrent,dc2,0,0,0) && RUN(opengl,wglDeleteContext,ctx,0,0,0));
    assert(RUN(ui,DestroyWindow,a,0,0,0) && RUN(ui,DestroyWindow,b,0,0,0));
    assert(!m->d.raw_mask && !m->d.no_legacy);
    assert(!RUN(opengl,GetPixelFormat,dc1,0,0,0));
    assert(RUN(ui,UnregisterClassW,one,0,0,0) && RUN(ui,UnregisterClassA,main_name,0,0,0));
    assert(!RUN(ui,GetClassInfoExW,0,helper_name,out,0));
    u64 avrt=w_module(m,N("avrt"));
    assert(!RUN(core,GetProcAddress,avrt,N("Missing"),0,0) && LAST==127);
}

static u64 resource_boot(Machine *m,u64 p)
{
    static const GUID ids[]={
        {0x3eb685db,0x65f9,0x4cf6,{0xa0,0x3a,0xe3,0xef,0x65,0x72,0x9f,0x3d}},
        {0xfdd39ad0,0x238f,0x46af,{0xad,0xb4,0x6c,0x85,0x48,0x03,0x69,0xc7}}};
    for(int j=0;j<2;j++){
        assert(!RUN(core,SHGetKnownFolderPath,w_copy(m,ids+j,16),0,0,p));
        u64 folder=GET(p,8);
        wchar_t path[260];
        assert(w_path(m,folder,1,path));
        assert(!wcscmp(path,j?L"saves\\User\\Documents":L"saves\\User\\AppData\\Roaming"));
        RUN(core,CoTaskMemFree,folder,0,0,0);
    }
    u64 path=W("G:\\Data\\data.unity3d");
    u64 h=RUN(core,_wfopen,path,W("rb"),0,0);
    assert(h && !RUN(core,_fseeki64,h,0x80d90fa8,SEEK_SET,0));
    assert(RUN(core,_ftelli64,h,0,0,0)==0x80d90fa8);
    return h;
}

typedef struct Playback {u64 device,client,sink,event,fmt;} Playback;
static u64 sound_method(Machine *m,u64 obj,u32 slot,u64 b,u64 c,u64 d)
{
    u64 prior=m->cpu.rip;
    m->cpu.rip=GET(GET(obj,8)+8*slot,8);
    u64 hr=call(m,w_audio,"@dispatch",obj,b,c,d);
    m->cpu.rip=prior;
    return hr;
}
static Playback audio_boot(Machine *m,u64 p,u32 duration)
{
    static const u32 guid[]={0xbcde0395,0x467ce52f,0x57c43d8e,0x2e699192};
    static const u32 stereo[]={0x2fffe,48000,384000,0x200008,0x200016,3,
        3,0x100000,0xaa000080,0x719b3800};
    u64 iid=p+32,fmt=N(stereo);
    PUT(iid,4,0xa95664d2);ARG(4,p);
    assert(!RUN(audio,CoCreateInstance,N(guid),0,1,iid));
    assert(!sound_method(m,GET(p,8),4,0,1,p));
    u64 device=GET(p,8);
    PUT(iid,4,0x7ed4ee07);
    assert(sound_method(m,device,3,iid,1,0)==0x80004002u && !GET(p,8));
    PUT(iid,4,0x1cb9ad4c);
    assert(!sound_method(m,device,3,iid,1,0));
    u64 client=GET(p,8);
    assert(sound_method(m,client,4,p,0,0)==0x88890001u);
    assert(!sound_method(m,client,8,p,0,0));
    u64 mix=GET(p,8);
    assert(!memcmp(R(mix,sizeof stereo),stereo,sizeof stereo));
    assert(!sound_method(m,client,7,0,mix,p) && !GET(p,8));
    assert(sound_method(m,client,7,1,mix,0)==0x88890008u);
    for(int i=0;i<4;i++){
        static const u32 offsets[]={8,18,20,39};
        u64 field=fmt+offsets[i],value=GET(field,1);
        PUT(field,1,value^1);
        assert(sound_method(m,client,7,0,fmt,p)==1 && !memcmp(R(GET(p,8),sizeof stereo),stereo,sizeof stereo));
        RUN(core,CoTaskMemFree,GET(p,8),0,0,0);
        PUT(field,1,value);
    }
    assert(!sound_method(m,client,7,0,fmt,p) && !GET(p,8));
    ARG(4,0);ARG(5,fmt);
    assert(!sound_method(m,client,3,0,0x40000,duration));
    assert(sound_method(m,client,3,0,0x40000,duration)==0x88890002u);
    assert(!sound_method(m,client,5,p,0,0) && GET(p,8)==(duration==200000?200000u:426667u));
    assert(sound_method(m,client,10,0,0,0)==0x88890014u);
    u64 event=RUN(core,CreateEventA,0,0,0,0);
    assert(event && !sound_method(m,client,13,event,0,0));
    PUT(iid,4,0xf294acfc);
    assert(!sound_method(m,client,14,iid,p,0));
    u64 sink=GET(p,8);
    assert(!sound_method(m,sink,3,480,p,0));
    memset(M(GET(p,8),3840),0,3840);
    PUT(GET(p,8),4,0x3f000000);
    assert(sound_method(m,sink,3,1,p,0)==0x88890007u);
    assert(sound_method(m,client,12,0,0,0)==0x8889000bu);
    assert(sound_method(m,sink,4,400,0,0)==0x88890009u);
    assert(!sound_method(m,sink,4,480,0,0));
    assert(!sound_method(m,client,10,0,0,0));
    Playback playback={device,client,sink,event,fmt};
    return playback;
}

static void restore_boot(Machine *m,const Playback *a,u64 archive,u64 p)
{
    assert(RUN(core,_ftelli64,archive,0,0,0)==0x80d90fa8);
    assert(!RUN(core,_fseeki64,archive,0,SEEK_SET,0));
    assert(RUN(core,fread,p,1,8,archive)==8 && !memcmp(R(p,8),"Unity123",8));
    assert(!RUN(core,fclose,archive,0,0,0));
    assert(w_ready(m,a->event,1) && !w_ready(m,a->event,1));
    assert(!sound_method(m,a->client,6,p,0,0) && GET(p,4)==480);
    assert(sound_method(m,a->sink,3,481,p,0)==0x88890006u);
    w_delay(m,5);
    assert(!sound_method(m,a->client,6,p,0,0) && GET(p,4)==240);
    assert(w_ready(m,a->event,1));
    assert(sound_method(m,a->client,12,0,0,0)==0x88890005u);
    assert(!sound_method(m,a->client,11,0,0,0) && sound_method(m,a->client,11,0,0,0)==1);
    assert(!sound_method(m,a->client,12,0,0,0));
    assert(!sound_method(m,a->sink,2,0,0,0) && !sound_method(m,a->client,2,0,0,0));
    PUT(p+32,4,0x1cb9ad4c);ARG(4,p);
    assert(!sound_method(m,a->device,3,p+32,1,0));
    ARG(4,0);ARG(5,a->fmt);
    assert(!sound_method(m,GET(p,8),3,0,0,0));
    assert(sound_method(m,GET(p,8),13,a->event,0,0)==0x88890011u);
}

static s16 captured[2*1100];
static u32 frames;
static void collect_pcm(Machine *m,const s16 *pcm,u32 n)
{
    assert(m->d.rate==(frames<1000?48000u:44100u));
    assert(n<=1100-frames);
    memcpy(captured+2*frames,pcm,4*n);
    frames+=n;
}

/* Rewind while the endpoint is primed, before its first Start. */
static void wasapi_replay(Machine *m)
{
    assert(w_load(m,&demo,image,BASE));
    m->cpu.rsp-=256;m->audio_service=w_audio;
    u64 p=w_alloc(m,64);
    Playback a=audio_boot(m,p,200000);
    /* 17 ms consumes 816 frames. The initial 480 leave 336 due. Refill
       twice without another tick and check both the event and the balance. */
    assert(w_ready(m,a.event,1));
    w_delay(m,17);
    assert(!sound_method(m,a.client,6,p,0,0) && !GET(p,4) && w_ready(m,a.event,1));
    assert(!sound_method(m,a.sink,3,240,p,0) && !sound_method(m,a.sink,4,240,2,0));
    assert(w_ready(m,a.event,1) && !sound_method(m,a.client,6,p,0,0) && !GET(p,4));
    assert(!sound_method(m,a.sink,3,240,p,0) && !sound_method(m,a.sink,4,240,2,0));
    assert(!sound_method(m,a.client,6,p,0,0) && GET(p,4)==144);
    assert(!sound_method(m,a.client,11,0,0,0));
    assert(!sound_method(m,a.client,12,0,0,0));
    assert(w_ready(m,a.event,1));
    m->output=collect_pcm;
    assert(!sound_method(m,a.sink,3,1,p,0));
    PUT(GET(p,8),4,0x3f800000);
    assert(!sound_method(m,a.sink,4,1,0,0));
    assert(!sound_method(m,a.client,12,0,0,0) && !frames);
    static const float stereo[]={0.5f,-0.25f,2.0f,-1.0f};
    for(int j=0;j<2;j++){
        assert(!sound_method(m,a.sink,3,480,p,0));
        u64 samples=GET(p,8);
        for(int i=0;i<240;i++) memcpy(M(samples+16*i,16),stereo,16);
        assert(!sound_method(m,a.sink,4,480,j?2:0,0));
    }
    assert(!frames && !w_ready(m,a.event,0));
    u32 size=w_size(m);
    u8 *checkpoint=malloc(size);
    assert(checkpoint && w_checkpoint(m,checkpoint,0));
    s16 first[2200];
    for(int pass=0;pass<2;pass++){
        if(pass) assert(w_restore(m,checkpoint,size));
        frames=0;
        assert(!sound_method(m,a.client,10,0,0,0) && frames==960);
        assert(!w_ready(m,a.event,0));
        w_delay(m,5);
        assert(!RUN(core,WaitForSingleObject,a.event,0,0,0));
        assert(!sound_method(m,a.client,6,p,0,0) && GET(p,4)==720);
        assert(!sound_method(m,a.sink,3,40,p,0));
        for(int i=0;i<20;i++) memcpy(M(GET(p,8)+16*i,16),stereo,16);
        assert(!sound_method(m,a.sink,4,40,0,0) && frames==1000);
        assert(!sound_method(m,a.client,11,0,0,0));
        assert(!sound_method(m,a.sink,2,0,0,0) && !sound_method(m,a.client,2,0,0,0));
        /* Reactivate with polling, 16-bit PCM and a fractional ms clock. */
        ARG(4,p);PUT(p+32,4,0x1cb9ad4c);
        assert(!sound_method(m,a.device,3,p+32,1,0));
        u64 client=GET(p,8);
        assert(!sound_method(m,client,8,p,0,0));
        RUN(core,CoTaskMemFree,GET(p,8),0,0,0);
        static const u16 pcm16[]={1,2,44100,0,45328,2,4,16,0};
        u64 fmt=N(pcm16);
        assert(!sound_method(m,client,7,0,fmt,p));
        ARG(4,0);ARG(5,fmt);
        assert(!sound_method(m,client,3,0,0,200000));
        PUT(p+32,4,0xf294acfc);
        assert(!sound_method(m,client,14,p+32,p,0));
        u64 sink=GET(p,8);
        assert(!sound_method(m,client,10,0,0,0));
        assert(!sound_method(m,sink,3,100,p,0));
        for(int i=0;i<100;i++) PUT(GET(p,8)+4*i,4,0xfedc0123);
        assert(!sound_method(m,sink,4,100,0,0) && frames==1100);
        w_delay(m,1);
        assert(!sound_method(m,client,6,p,0,0) && GET(p,4)==56);
        static const s16 want[]={16384,-8192,32767,-32768};
        for(int i=0;i<2200;i++){
            int value=i<960 || (i>=1920 && i<2000)?want[i%4]:
                      i<1920?0:i%2?-292:291;
            assert(captured[i]==value);
        }
        if(!pass) memcpy(first,captured,sizeof first);
        else assert(!memcmp(first,captured,sizeof first));
    }
    free(checkpoint);
    w_destroy(m);
}

/* A 2048-frame float endpoint must feed XAudio2 once, including after F6. */
static u32 mixed_blocks;
static void mixed_pcm(Machine *m,const s16 *pcm,u32 n)
{
    assert(n==800 && m->d.rate==48000 && mixed_blocks<3);
    for(u32 i=0;i<2*n;i++){
        u32 pos=mixed_blocks*1600+i;
        assert(pcm[i]==(pos==0?16384:pos==4095?-8192:0));
    }
    mixed_blocks++;
}
static void shared_replay(Machine *m)
{
    assert(w_load(m,&demo,image,BASE));
    m->cpu.rsp-=256;m->audio_service=w_audio;m->output=mixed_pcm;
    u64 p=w_alloc(m,64);
    assert(!RUN(xaudio2,XAudio2Create,p,0,1,0) && m->mix_frame);
    Playback a=audio_boot(m,p,426666);
    assert(!sound_method(m,a.client,4,p,0,0) && GET(p,4)==2048);
    assert(!sound_method(m,a.sink,3,1568,p,0));
    u64 tail=GET(p,8);
    memset(M(tail,1568*8),0,1568*8);
    PUT(tail+1568*8-4,4,0xbe800000);
    assert(!sound_method(m,a.sink,4,1568,0,0) && !mixed_blocks);
    u32 size=w_size(m);
    u8 *checkpoint=malloc(size);
    assert(checkpoint && w_checkpoint(m,checkpoint,0));
    for(int pass=0;pass<2;pass++){
        if(pass) assert(w_restore(m,checkpoint,size));
        mixed_blocks=0;
        for(int i=0;i<4;i++) m->mix_frame(m);
        assert(mixed_blocks==3 && !sound_method(m,a.client,6,p,0,0) && !GET(p,4));
    }
    free(checkpoint);
    w_destroy(m);
}
