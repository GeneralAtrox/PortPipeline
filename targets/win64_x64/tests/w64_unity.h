/* The only executable modules here are generated from unity_images(). */
static void unity_files(Machine *m,u64 buf)
{
    static const GUID low={0xa520a1a4,0x1780,0x4ff6,{0xbd,0x18,0x16,0x73,0x43,0xc5,0xaf,0x16}};
    assert(!RUN(core,SHGetKnownFolderPath,w_copy(m,&low,sizeof low),0,0,buf));
    u64 dir=GET(buf,8);
    assert(!wcscmp(w_wide(m,dir),L"G:\\User\\AppData\\LocalLow"));
    wchar_t host[260];
    assert(w_path(m,dir,1,host) && !wcscmp(host,L"saves\\User\\AppData\\LocalLow"));
    DWORD attr=GetFileAttributesW(host);
    assert(attr!=INVALID_FILE_ATTRIBUTES && (attr&FILE_ATTRIBUTE_DIRECTORY));
    RUN(core,CoTaskMemFree,dir,0,0,0);
    ARG(4,0);ARG(5,FIND_FIRST_EX_LARGE_FETCH);
    u64 find=RUN(winapi,FindFirstFileExW,W("G:\\Data\\*.dat"),1,buf,0);
    assert(find!=BAD64 && !wcscmp(w_wide(m,buf+44),L"global-metadata.dat"));
    assert(RUN(core,FindClose,find,0,0,0));
    u64 paths[]={W("G:\\Data\\global-metadata.dat"),W("G:\\Data\\data.unity3d")};
    for(int j=0;j<2;j++){
        ARG(4,OPEN_EXISTING);ARG(5,0);ARG(6,0);
        u64 file=RUN(core,CreateFileW,paths[j],GENERIC_READ,FILE_SHARE_READ,0);
        assert(file!=BAD64);
        ARG(4,0);
        u64 map=RUN(core,CreateFileMappingW,file,0,PAGE_READONLY,0);
        assert(map && RUN(core,CloseHandle,file,0,0,0));
        u64 view=RUN(core,MapViewOfFile,map,FILE_MAP_READ,0,0);
        assert(view && RUN(core,CloseHandle,map,0,0,0));
        assert(!memcmp(R(view,8),"Unity123",8));
        assert(RUN(core,VirtualQuery,view,buf,48,0)==48);
        assert(GET(buf+40,4)==MEM_MAPPED && GET(buf+36,4)==PAGE_READONLY);
        assert(RUN(core,UnmapViewOfFile,view,0,0,0));
    }
    ARG(4,CREATE_ALWAYS);ARG(5,0);ARG(6,0);
    u64 save=RUN(core,CreateFileW,W("G:\\User\\AppData\\LocalLow\\test.tmp"),GENERIC_WRITE,0,0);
    assert(save!=BAD64 && RUN(core,CloseHandle,save,0,0,0));
    assert(RUN(core,MoveFileA,N("..\\User\\AppData\\LocalLow\\test.tmp"),N("..\\User\\AppData\\LocalLow\\test.sav"),99,0));
    assert(RUN(core,LocalFileTimeToFileTime,buf,buf+16,0,0) && GET(buf,8)==GET(buf+16,8));
    assert(!w_net(m,"ws2_32#55") && LAST==11004);
    assert(!w_net(m,"ws2_32#56") && LAST==11004);
    assert(!RUN(core,LoadLibraryW,W("steam_api64.dll"),0,0,0) && LAST==126);
}

static void unity_exceptions(Machine *m,u64 lib,u64 buf)
{
    u64 first=RUN(core,AddVectoredExceptionHandler,0,w_lookup(m,lib,N("resume")),0,0);
    u64 second=RUN(core,AddVectoredExceptionHandler,1,w_lookup(m,lib,N("search")),0,0);
    assert(first && second && first!=second);
    u64 pc=m->cpu.rip,sp=m->cpu.rsp;
    PUT(sp,8,pc);PUT(buf,8,99);
    assert(RUN(core,RaiseException,0x12345678,0,1,buf)==654);
    assert(!m->stopped && m->cpu.rip==pc && m->cpu.rsp==sp+8);
    m->cpu.rsp=sp;
    assert(RUN(core,RemoveVectoredExceptionHandler,first,0,0,0));
    assert(!RUN(core,RemoveVectoredExceptionHandler,first,0,0,0));
    assert(RUN(core,RemoveVectoredExceptionHandler,second,0,0,0));
    u64 region=buf+2048,row=region+64,stack=region+128;
    PUT(row,4,0);PUT(row+4,4,32);PUT(row+8,4,48);PUT(region+48,4,1);
    assert(RUN(core,RtlAddFunctionTable,row,1,region,0));
    assert(RUN(core,RtlLookupFunctionEntry,region+5,stack+8,0,0)==row && GET(stack+8,8)==region);
    PUT(stack,8,pc);PUT(buf+152,8,stack);
    ARG(4,buf);ARG(5,0);ARG(6,stack+16);ARG(7,0);
    assert(!RUN(core,RtlVirtualUnwind,0,region,region+5,row));
    assert(GET(buf+248,8)==pc && GET(buf+152,8)==stack+8 && GET(stack+16,8)==stack);
    assert(RUN(core,RtlDeleteFunctionTable,row,0,0,0));
    PUT(sp,8,region+5);PUT(sp+8,8,0);
    assert(RUN(winapi,RtlUnwind,sp+8,region+9,0,123)==123);
    assert(!m->stopped && m->cpu.rip==region+9 && m->cpu.rsp==sp+8);
    m->cpu.rip=pc;m->cpu.rsp=sp;
}

static void unity_boot(Machine *m)
{
    FILE *f=fopen("unity/image.bin","rb");
    assert(f && w_load_file(m,&program,f,BASE));fclose(f);
    assert(m->dx_service==w_d3d11);
    m->steady=1;
    w_args(m,L"G:\\bin\\app.exe");
    w_boot(m);
    for(int i=0;i<500 && m->cpu.rip && !m->stopped;i++) w_step(m);
    assert(!m->stopped && !m->cpu.trap && !m->cpu.rip && m->cpu.rax==122);
    m->cpu.rsp-=256;
    u64 buf=w_alloc(m,4096),lib=w_module(m,N("baselib"));
    assert(lib && RUN(core,GetModuleFileNameW,lib,buf,260,0));
    assert(!wcscmp(w_wide(m,buf),L"G:\\bin\\baselib.dll"));
    assert(RUN(winapi,GetModuleFileNameA,lib,buf,260,0) && !strcmp(STR(buf),"G:\\bin\\baselib.dll"));
    assert(RUN(core,GetModuleFileNameW,lib,buf,4,0)==4 && LAST==122 && !GET(buf+6,2));
    assert(!RUN(core,GetModuleFileNameW,lib+1,buf,260,0) && LAST==126);
    PUT(buf,4,0);
    assert(!RUN(platform,GetLogicalProcessorInformationEx,0xffff,0,buf,0) && LAST==122);
    assert(GET(buf,4)>96 && RUN(platform,GetLogicalProcessorInformationEx,0xffff,buf+8,buf,0));
    unity_files(m,buf);
    unity_exceptions(m,lib,buf);
    assert(!RUN(threads,WaitOnAddress,buf,buf,3,0) && LAST==87);
    assert(!RUN(threads,WaitOnAddress,1,buf,4,0) && LAST==998);
    RUN(threads,InitializeSRWLock,buf,0,0,0);
    RUN(threads,InitializeConditionVariable,buf+8,0,0,0);
    RUN(threads,AcquireSRWLockShared,buf,0,0,0);
    assert(!RUN(threads,SleepConditionVariableSRW,buf+8,buf,0,1) && LAST==ERROR_TIMEOUT);
    assert(!RUN(threads,TryAcquireSRWLockExclusive,buf,0,0,0));
    RUN(threads,ReleaseSRWLockShared,buf,0,0,0);
    assert(!GET(buf,8));
    u64 reserve=RUN(core,VirtualAlloc,0,3ull<<30,MEM_RESERVE,PAGE_NOACCESS);
    u64 last=reserve+(3ull<<30)-4096;
    assert(reserve && RUN(core,VirtualAlloc,last,4096,MEM_COMMIT,PAGE_READWRITE)==last);
    PUT(last,8,123);assert(RUN(core,VirtualProtect,last,4096,PAGE_READONLY,buf) && GET(buf,4)==4);
    assert(!w_try_ptr(m,last,8,1) && GET(last,8)==123);
    assert(RUN(core,VirtualQuery,reserve,buf,48,0)==48 && GET(buf+24,8)==last-reserve);
    assert(GET(buf+32,4)==MEM_RESERVE);
    u64 fn=w_lookup(m,lib,N("worker")),h=w_spawn(m,fn,777);
    assert(h && !RUN(core,GetThreadContext,h,buf,0,0) && LAST==ERROR_NOT_READY);
    assert(RUN(core,OpenThread,0,0,2,0)==h);
    assert(!RUN(core,SuspendThread,h,0,0,0) && RUN(core,SuspendThread,h,0,0,0)==1);
    assert(!w_schedule(m,32) && !GET(h,4));
    PUT(buf+48,4,CONTEXT_ALL);
    assert(RUN(core,GetThreadContext,h,buf,0,0));
    assert(GET(buf+248,8)==fn && GET(buf+128,8)==777 && GET(buf+152,8)==m->d.jobs[0].teb-40);
    assert(!RUN(core,GetThreadContext,123,buf,0,0) && LAST==6);
    assert(!RUN(core,GetThreadContext,h,0,0,0) && LAST==998);
    u64 list=RUN(core,CreateToolhelp32Snapshot,TH32CS_SNAPTHREAD,0,0,0);
    PUT(buf,4,sizeof(THREADENTRY32));
    assert(list!=BAD64 && RUN(winapi,Thread32First,list,buf,0,0) && GET(buf+8,4)==1);
    assert(RUN(winapi,Thread32Next,list,buf,0,0) && GET(buf+8,4)==2);
    assert(!RUN(winapi,Thread32Next,list,buf,0,0) && LAST==18);
    assert(RUN(core,CloseHandle,list,0,0,0));
    for(u32 i=0;i<4;i++){
        const WModule *mod=program.modules+i;
        u64 base=BASE+mod->offset;
        u32 slot=mod->offset?i+1:0; /* EXE always owns TLS slot zero. */
        assert(GET(base+mod->index,4)==slot && w_call(m,w_lookup(m,base,N("worker")),0,0,0,0)==41);
        u64 a=GET(GET(STACK64+0x58,8)+8*slot,8),b=GET(GET(m->d.jobs[0].teb+0x58,8)+8*slot,8);
        assert(a!=b && GET(a,4)==41 && GET(b,4)==40);
    }
    assert(RUN(core,ResumeThread,h,0,0,0)==2);
    assert(RUN(core,ResumeThread,h,0,0,0)==1);
    w_schedule(m,128);
    assert(GET(h,4) && GET(h+8,4)==42);
    w_free(m,buf);
}

#define COM(o,k,a,b,c) w_call(m,GET(GET(o,8)+8*(k),8),o,a,b,c)
static void unity_frame(Machine *m,u64 factory,u64 device,u64 ctx)
{
    u64 out=w_alloc(m,256),desc=out+64,color=out+192;
    PUT(desc,4,32);PUT(desc+4,4,24);PUT(desc+16,4,28);PUT(desc+28,4,1);
    assert(COM(device,33,D3D11_FEATURE_THREADING,0,8)==0x80070057u);
    assert(!COM(factory,8,1,2,0) && !COM(factory,9,out,0,0) && GET(out,8)==1);
    assert(!COM(factory,10,device,desc,out));
    u64 chain=GET(out,8);
    assert(!COM(chain,9,0,0,out+8));
    assert(!COM(device,9,GET(out+8,8),0,out+16));
    PUT(color,4,0x3f800000);PUT(color+12,4,0x3f800000);
    assert(!COM(ctx,50,GET(out+16,8),color,0) && !COM(chain,8,0,0,0));
    u64 player=w_module(m,N("UnityPlayer")),lib=w_module(m,N("baselib"));
    u64 main=w_lookup(m,player,N("UnityMain2")),data=w_lookup(m,lib,N("cpu_id"));
    u32 n=w_size(m);
    u8 *a=malloc(n),*b=malloc(n);
    assert(a && b && n<32u<<20 && w_checkpoint(m,a,0));
    assert(GET(m->d.framebuffer,4)==0xffff0000);
    for(int i=0;i<3;i++){
        PUT(data,4,18);
        assert(w_call(m,main,0,0,0,0)==123);
        assert(w_restore(m,a,n) && GET(data,4)==17);
        assert(w_checkpoint(m,b,0) && !memcmp(a,b,n));
    }
    FILE *f=fopen("unity.bin","wb");
    assert(f && fwrite(a,1,n,f)==n && !fclose(f));
    free(a);free(b);
}
#undef COM
