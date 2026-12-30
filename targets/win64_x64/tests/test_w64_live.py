"""A real PE is compiler input only. Time its translated C and check every ticket."""
import hashlib
import subprocess

import pytest
from test_w64_faults import build_fixture, COMMON
from test_w64_port import build, gate, generate

GUEST = r'''
extern "C" long _InterlockedExchangeAdd(volatile long *,long);
#pragma intrinsic(_InterlockedExchangeAdd)
IMPORT unsigned WaitForSingleObject(void *,unsigned);
IMPORT int WaitOnAddress(volatile void *,void *,Q,unsigned);
IMPORT void AcquireSRWLockExclusive(void *);
IMPORT void ReleaseSRWLockExclusive(void *);
IMPORT int TlsSetValue(unsigned,void *);
IMPORT void *TlsGetValue(unsigned);
IMPORT unsigned GetCurrentThreadId();
struct Job {
    void *event;
    Q lock;
    volatile long go,next;
    unsigned tls,ready,done,errors;
    unsigned result[4096];
};
EXPORT unsigned run(Job *p){
    unsigned id=GetCurrentThreadId();
    unsigned *local=slot();
    if(*local!=42 || !TlsSetValue(p->tls,local)) return 9;
    *local=id;
    AcquireSRWLockExclusive(&p->lock);
    ++p->ready;
    ReleaseSRWLockExclusive(&p->lock);
    if(WaitForSingleObject(p->event,~0u)) return 8;
    long zero=0;
    if(!WaitOnAddress(&p->go,&zero,4,~0u)) return 7;
    for(;;){
        unsigned ticket=_InterlockedExchangeAdd(&p->next,1);
        if(ticket>=4096) break;
        unsigned x=ticket+1;
        for(unsigned i=0;i<8192;i++){
            x^=x<<13;x^=x>>17;x^=x<<5;
        }
        p->result[ticket]=x;
    }
    AcquireSRWLockExclusive(&p->lock);
    ++p->done;
    if(*local!=id || TlsGetValue(p->tls)!=local) ++p->errors;
    ReleaseSRWLockExclusive(&p->lock);
    return id;
}
EXPORT void pool(void *,Job *p,void *){run(p);}
IMPORT int SleepConditionVariableCS(void *,void *,unsigned);
IMPORT void EnterCriticalSection(void *);
IMPORT void LeaveCriticalSection(void *);
IMPORT int ReleaseMutex(void *);
IMPORT int ReleaseSemaphore(void *,long,long *);
extern "C" unsigned char _InterlockedCompareExchange128(volatile __int64 *,__int64,__int64,__int64 *);
extern "C" long _InterlockedCompareExchange(volatile long *,long,long);
extern "C" long _InterlockedIncrement(volatile long *);
#pragma intrinsic(_InterlockedCompareExchange128,_InterlockedCompareExchange,_InterlockedIncrement)
struct Sync {
    __int64 pair[2];
    long counter,inc;
    void *mutex,*sem;
    Q cv,cs[5];
    unsigned ready,go,done;
};
EXPORT unsigned sync(Sync *s){
    EnterCriticalSection(s->cs);
    s->ready++;
    while(!s->go) if(!SleepConditionVariableCS(&s->cv,s->cs,~0u)) return 0;
    LeaveCriticalSection(s->cs);
    __int64 old[2]={0,0};
    for(int k=0;k<10000;k++){
        while(!_InterlockedCompareExchange128(s->pair,old[1]+3,old[0]+1,old)){
            if(old[1]!=old[0]*3) return 0;
        }
        long value=0,prior;
        while((prior=_InterlockedCompareExchange(&s->counter,value+1,value))!=value) value=prior;
        _InterlockedIncrement(&s->inc);
    }
    if(WaitForSingleObject(s->mutex,~0u)) return 0;
    s->done++;
    return ReleaseMutex(s->mutex) && ReleaseSemaphore(s->sem,1,0);
}
IMPORT int InitOnceExecuteOnce(void *,int (*)(void *,void *,void **),void *,void **);
IMPORT int SetEvent(void *);
struct Once {Q once;void *event;volatile long entered,count;};
EXPORT int inside(void *,void *arg,void **){
    Once *p=(Once *)arg;
    _InterlockedIncrement(&p->entered);
    return WaitForSingleObject(p->event,2000)==0;
}
EXPORT unsigned enter(Once *p){return InitOnceExecuteOnce(p,inside,p,0);}
EXPORT unsigned notify(Once *p){
    while(!p->entered){}
    return SetEvent(p->event);
}
EXPORT unsigned accumulate(Once *p){
    for(int i=0;i<12000;i++) _InterlockedIncrement(&p->count);
    return 42;
}
extern "C" int entry(){return 0;}
'''


@pytest.fixture(scope='module')
def live_image(tmp_path_factory):
    root=tmp_path_factory.mktemp('live')
    (root/'demo.cpp').write_text(COMMON+GUEST)
    (root/'sync.def').write_text('LIBRARY api-ms-win-core-synch-l1-2-0.dll\nEXPORTS\nWaitOnAddress\n')
    vc=gate.VS/'Auxiliary/Build/vcvars64.bat'
    cmd=(f'set "PATH={gate.INSTALLER};%PATH%" && call "{vc}" -vcvars_ver=14.44 >nul && '
         'lib /nologo /machine:x64 /def:sync.def /out:sync.lib && '
         'cl /nologo /W4 /WX /O2 /GS- /Zl demo.cpp /link /WX sync.lib kernel32.lib '
         '/nodefaultlib /entry:entry /subsystem:console /include:_tls_used')
    subprocess.run(cmd,shell=True,cwd=root,check=True,timeout=90)
    out=root/'gen'
    info=generate(root/'demo.exe',out,arena_mib=64)
    assert not (info['unresolved'] or info['refused'] or info['hook_count'])
    units=[out/name for name in info['units']]
    assert 'xv_locked(' in ''.join(u.read_text() for u in units)
    return out,units,[],[]


@pytest.mark.parametrize('compiler',gate.COMPILERS)
def test_parallel(tmp_path,compiler,live_image):
    out,units,outputs,records=live_image
    runtime=[src for src in build.pack_sources({'core','eh','winapi','platform'}) if src.name!='desktop.c']
    (tmp_path/'image.bin').write_bytes((out/'image.bin').read_bytes())
    runtime.extend(build.BASE/f'{name}.c' for name in ('session','session_events','session_other','session_file'))
    build_fixture(tmp_path,compiler,runtime,units,'w64_live.c')
    for mode in ('off','on'):
        run=subprocess.run([tmp_path/'test.exe','--mt-live',mode],cwd=tmp_path,check=True,
                           capture_output=True,text=True,timeout=90)
        data=(tmp_path/'result.bin').read_bytes()
        assert len(data)==4096*4 and (not outputs or data==outputs[0])
        if not outputs:
            outputs.append(data)
        print(compiler,mode,hashlib.sha256(data).hexdigest(),run.stdout.strip())

    for option in ('--record','--replay'):
        subprocess.run([tmp_path/'test.exe','--mt-live','on',option,'original.rec'],cwd=tmp_path,
                       check=True,timeout=30)
        stream=(tmp_path/'played.rec').read_bytes()
        assert stream.startswith(b'PORTREC1')
        point=hashlib.sha256((tmp_path/'parked.bin').read_bytes()).hexdigest()
        if not records:
            records.append((stream,point))
        assert (stream,point)==records[0]
        assert (tmp_path/'result.bin').read_bytes()==outputs[0]
        (tmp_path/'original.rec').write_bytes(records[0][0])
        print(compiler,option,hashlib.sha256(stream).hexdigest(),point)
