/* MSVCP140 dependencies, exercised without loading a guest DLL. */
#include <time.h>
#define UC(n,a,b,c,d) RUN(ucrt,n,a,b,c,d)
#define TP(n,a,b,c,d) RUN(scheduling,n,a,b,c,d)

static u64 redist(Machine *m)
{
    u64 text=N("abcde"),p=w_alloc(m,512);
    assert(UC(__strncnt,text,3,0,0)==3 && UC(__strncnt,text,80,0,0)==5);
    assert(!wcscmp(w_wide(m,UC(_wsetlocale,0,W("C"),0,0)),L"C"));
    assert(!UC(___lc_collate_cp_func,0,0,0,0));
    u64 days=UC(_Getdays,0,0,0,0),months=UC(_Getmonths,0,0,0,0);
    assert(!strncmp(STR(days),":Sun:Sunday",11) && strstr(STR(months),":Dec:December"));
    assert(wcsstr(w_wide(m,UC(_W_Getdays,0,0,0,0)),L":Sat:Saturday"));
    assert(wcsstr(w_wide(m,UC(_W_Getmonths,0,0,0,0)),L":Apr:April"));
    struct tm tm={.tm_year=124,.tm_mon=1,.tm_mday=29,.tm_wday=4,.tm_yday=59};
    u64 stamp=w_copy(m,&tm,sizeof tm),vec=UC(_Gettnames,0,0,0,0),wide=UC(_W_Gettnames,0,0,0,0);
    assert(vec && wide && vec!=wide);
    ARG(4,vec);
    assert(UC(_Strftime,p,64,N("%a %F"),stamp)==14 && !strcmp(STR(p),"Thu 2024-02-29"));
    ARG(4,wide);
    assert(UC(_Wcsftime,p,64,W("%B %d"),stamp)==11 && !wcscmp(w_wide(m,p),L"February 29"));
    PUT(p,4,4);PUT(p+4,4,8);PUT(p+8,4,4);
    PUT(p+40,8,p+80);PUT(p+84,4,12);
    assert(RUN(vcruntime,__AdjustPointer,p+32,p,0,0)==p+56);
    PUT(p+4,4,-1);
    assert(RUN(vcruntime,__AdjustPointer,p+32,p,0,0)==p+36);
    assert(!RUN(vcruntime,__uncaught_exception,0,0,0,0));
    u64 depth=RUN(vcruntime,__processing_throw,0,0,0,0);
    assert(depth==m->cpu.gs_base+W_TEB_UNCAUGHT);
    PUT(depth,4,2);
    assert(RUN(vcruntime,__uncaught_exceptions,0,0,0,0)==2);
    assert(RUN(vcruntime,__uncaught_exception,0,0,0,0)==1);
    PUT(m->cpu.gs_base+W_TEB_UNCAUGHT,4,0);
    u64 input=W("1.5!");
    UC(wcstof,input,p,0,0);
    assert(m->cpu.zmm[0].d[0]==0x3fc00000 && GET(p,8)==input+6);
    m->cpu.zmm[0].q[0]=0x3ff0000000000000ull;
    assert((s32)UC(_ldclass,0,0,0,0)==FP_NORMAL);
    UC(lgamma,0,0,0,0);assert(!m->cpu.zmm[0].q[0]);
    m->cpu.zmm[0].q[0]=0x4000000000000000ull;
    UC(lgammal,0,0,0,0);assert(!m->cpu.zmm[0].q[0]);
    m->cpu.zmm[0].d[0]=0x3f800000;
    UC(lgammaf,0,0,0,0);assert(!m->cpu.zmm[0].d[0]);
    assert(!UC(_mkdir,N("pool"),0,0,0));
    u64 file=N("pool/file.bin"),stream=UC(_fsopen,file,N("wb"),0x40,0);
    assert(stream && !RUN(core,fclose,stream,0,0,0));
    assert(UC(_wrmdir,W("pool"),0,0,0)==BAD64);
    assert(!UC(_unlink,file,0,0,0) && !UC(_wrmdir,W("pool"),0,0,0));
    assert(UC(_wrmdir,W(".."),0,0,0)==BAD64);
    for(int i=0;i<2;i++){
        m->cpu.zmm[0].q[0]=0x3ff0000000000000ull;
        if(i) UC(log1pl,0,0,0,0);else UC(expm1l,0,0,0,0);
        double value;memcpy(&value,m->cpu.zmm,8);
        assert(fabs(value-(i?log(2.0):exp(1.0)-1))<1e-14);
    }
    assert(!UC(_timespec32_get,p,0,0,0));
    assert(UC(_timespec32_get,p,1,0,0) && UC(_timespec64_get,p+8,1,0,0));
    assert(GET(p,4)==GET(p+8,8) && GET(p+4,4)==GET(p+16,4) && GET(p+16,4)<1000000000);
    assert(!RUN(platform,GetThreadGroupAffinity,0,p,0,0));
    assert(RUN(platform,GetThreadGroupAffinity,BAD64-1,p,0,0) && GET(p,8) && !GET(p+8,8));
    memset(M(p,128),0,128);
    u64 work=RUN(winapi,CreateThreadpoolWork,BASE+0x1100,p+64,0,0);
    assert(work);PUT(p+64,8,work);
    RUN(winapi,SubmitThreadpoolWork,work,0,0,0);
    RUN(winapi,WaitForThreadpoolWorkCallbacks,work,1,0,0);
    assert(!GET(p+72,8));
    RUN(winapi,SubmitThreadpoolWork,work,0,0,0);
    RUN(winapi,SubmitThreadpoolWork,work,0,0,0);
    RUN(winapi,WaitForThreadpoolWorkCallbacks,work,0,0,0);
    assert(GET(p+72,8)==2);
    RUN(winapi,CloseThreadpoolWork,work,0,0,0);
    u64 timer=TP(CreateThreadpoolTimer,BASE+0x1100,p,0,0);
    u64 wait=TP(CreateThreadpoolWait,BASE+0x1100,p+24,0,0);
    u64 event=RUN(extra,CreateEventW,0,0,0,0);
    assert(timer && wait && timer!=wait && event);
    PUT(p,8,timer);PUT(p+24,8,wait);PUT(p+48,8,event);PUT(p+56,8,-20000);
    TP(SetThreadpoolTimer,timer,p+56,3,0);
    TP(SetThreadpoolWait,wait,event,0,0);
    return p;
}

static void exercise_pool(Machine *m,u64 p)
{
    u64 timer=GET(p,8),wait=GET(p+24,8),event=GET(p+48,8);
    PUT(event,4,1);w_delay(m,1);
    assert(!GET(event,4) && GET(p+32,8)==1 && !GET(p+40,8) && !GET(p+8,8));
    TP(SetThreadpoolWait,wait,event,p+56,0);
    w_delay(m,1);assert(GET(p+8,8)==1);
    w_delay(m,1);assert(GET(p+32,8)==2 && GET(p+40,8)==WAIT_TIMEOUT);
    m->d.ms+=2;w_poll_tasks(m);
    TP(WaitForThreadpoolTimerCallbacks,timer,0,0,0);
    assert(GET(p+8,8)==2);
    m->d.ms+=3;w_poll_tasks(m);
    TP(SetThreadpoolTimer,timer,0,0,0);
    TP(WaitForThreadpoolTimerCallbacks,timer,1,0,0);
    TP(SetThreadpoolWait,wait,event,0,0);TP(SetThreadpoolWait,wait,0,0,0);
    PUT(event,4,1);w_delay(m,8);
    assert(GET(p+8,8)==2 && GET(p+32,8)==2 && GET(event,4));
    TP(CloseThreadpoolTimer,timer,0,0,0);
    TP(CloseThreadpoolWait,wait,0,0,0);
    UC(_wsetlocale,0,W("en-US"),0,0);
    assert(UC(___lc_collate_cp_func,0,0,0,0)==65001);
}
#undef UC
#undef TP
