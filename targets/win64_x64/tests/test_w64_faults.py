"""Synthetic AMD64 DLLs supplied to the translator as data, never loaded."""
import hashlib
from pathlib import Path
import subprocess

import pytest
from test_w64_port import gate, build, generate
from test_w64_factorio import CPP, chain
from imports64 import resolve
from winx64.pe import PE

COMMON = r'''
#define EXPORT extern "C" __declspec(dllexport)
#define IMPORT extern "C" __declspec(dllimport)
typedef unsigned __int64 Q;
extern "C" int __C_specific_handler(){return 0;}
extern "C" int __CxxFrameHandler4(){return 0;}
''' + CPP[CPP.index('extern "C" unsigned __int64 __readgsqword'):]

PEER = r'''
EXPORT unsigned notices[4]={};
extern "C" int entry(void *,unsigned reason,void *){notices[reason]++;return 1;}
EXPORT int peer_load(volatile int *a){return *a;}
'''

DLL = r'''
IMPORT int peer_load(volatile int *);
EXPORT int nested(volatile int *a){return peer_load(a)+1;}
EXPORT int notices[4]={};
extern "C" int entry(void *,unsigned reason,void *){notices[reason]++;return 1;}
EXPORT volatile Q seen[16]={};
EXPORT int veh(Q **p){
    Q *r=p[0],*c=p[1];
    seen[0]=(unsigned)r[0];seen[1]=r[2];seen[2]=r[3];
    seen[3]=r[4];seen[4]=r[5];seen[5]=c[19];seen[6]=c[20];
    seen[7]=c[18];seen[8]=c[52];seen[9]++;
    if(!seen[10]) return 0;
    c[15]=0x9876;
    if(seen[11]) c[31]=seen[11];
    else if(seen[10]!=99) c[31]+=seen[10];
    return -1;
}
EXPORT __declspec(noinline) int load32(volatile int *a){return *a;}
EXPORT __declspec(noinline) void store32(volatile int *a,int b){*a=b;}
EXPORT __declspec(noinline) int quotient(int a,int b){return a/b;}
EXPORT __declspec(noinline) int spin(volatile int *a){
    unsigned n=0;
    while(*a) ++n;
    return n!=0;
}
IMPORT void *OpenThread(unsigned,int,unsigned);
IMPORT unsigned SuspendThread(void *);
IMPORT unsigned ResumeThread(void *);
IMPORT int GetThreadContext(void *,Q *);
IMPORT int SetThreadContext(void *,Q *);
EXPORT int collect_main(Q *regs){
    void *h=OpenThread(0x1a,0,1);
    if(!h || SuspendThread(h)) return 0;
    regs[6]=0x100003;
    int ok=GetThreadContext(h,regs);
    regs[27]+=64;
    ok=ok && SetThreadContext(h,regs);
    return ResumeThread(h)==1 && ok;
}
EXPORT unsigned freed=0;
EXPORT void dispose(unsigned *v){freed+=*v;}
IMPORT int FlsSetValue(unsigned,void*);
EXPORT unsigned item(unsigned *state){state[0]++;return FlsSetValue(state[1],state+2);}
EXPORT void work(void *,unsigned *state,void *w){if(w) item(state);}
EXPORT int init(void *,unsigned *state,void **out){state[3]++;*out=state;return 1;}
IMPORT unsigned short RtlCaptureStackBackTrace(unsigned,unsigned,void **,unsigned *);
EXPORT int trace(void **out,unsigned *hash){return RtlCaptureStackBackTrace(0,8,out,hash)+1;}
IMPORT void longjmp(void *,int);
EXPORT int cleanup=0;
EXPORT void jump_out(void *buf){
    __try {longjmp(buf,19);}
    __finally {cleanup++;}
}
'''

EXE = r'''
IMPORT int load32(volatile int *);
IMPORT int nested(volatile int *);
IMPORT int quotient(int,int);
IMPORT int trace(void **,unsigned *);
IMPORT void jump_out(void *);
IMPORT int __intrinsic_setjmpex(void *,void *);
extern "C" int entry(){return 37;}
EXPORT int seh(volatile int *a){
    __try {return load32(a)+1;}
    __except(1){return 71;}
}
EXPORT int divide(int b){
    __try {return quotient(17,b)+1;}
    __except(1){return 72;}
}
EXPORT int async_catch(volatile int *a){
    try {return nested(a)+1;} catch(...){return 73;}
}
EXPORT int callers(void **out,unsigned *hash){return trace(out,hash)+1;}
extern "C" void *_AddressOfReturnAddress();
#pragma intrinsic(_AddressOfReturnAddress)
EXPORT int unwind_jump(void *buf){
    int v=__intrinsic_setjmpex(buf,(char *)_AddressOfReturnAddress()-40);
    if(!v) jump_out(buf);
    return v;
}
'''


@pytest.fixture(scope='module')
def fault_images(tmp_path_factory):
    root=tmp_path_factory.mktemp('faults')
    (root/'peer.cpp').write_text(COMMON+PEER)
    (root/'guest.cpp').write_text(COMMON+DLL)
    (root/'demo.cpp').write_text(COMMON+EXE)
    (root/'crt.def').write_text('LIBRARY msvcrt.dll\nEXPORTS\nlongjmp\n__intrinsic_setjmpex\n')
    vc=gate.VS/'Auxiliary/Build/vcvars64.bat'
    commands=[f'set "PATH={gate.INSTALLER};%PATH%"',f'call "{vc}" -vcvars_ver=14.44 >nul',
              'lib /nologo /machine:x64 /def:crt.def /out:crt.lib']
    for source,libs in [('peer','/dll /out:peer.dll'),('guest','/dll /out:guest.dll peer.lib'),('demo','guest.lib')]:
        commands.append(f'cl /nologo /W4 /WX /O1 /EHa /GS- /Zl {source}.cpp /link /WX {libs} '
                        'kernel32.lib crt.lib /nodefaultlib /entry:entry /subsystem:console /include:_tls_used')
    subprocess.run(' && '.join(commands),shell=True,cwd=root,check=True,timeout=90)
    chain(root/'guest.dll','trace')
    image=root/'demo.exe'
    pe=PE(image.read_bytes())
    assert pe.handlers[pe.exports['async_catch']].kind=='fh4'
    assert pe.handlers[pe.exports['seh']].kind=='c_scope_table'
    out=root/'gen'
    info=generate(image,out,[root/'guest.dll',root/'peer.dll'],arena_mib=64)
    assert not (info['unresolved'] or info['hook_count'] or info['refused'])
    assert resolve('kernel32','QueueUserWorkItem')=='winapi'
    return out,[out/name for name in info['units']],[]


@pytest.mark.parametrize('compiler',gate.COMPILERS)
def test_guest_faults(tmp_path,compiler,fault_images):
    out,units,results=fault_images
    runtime=[src for src in build.pack_sources({'core','eh','winapi','platform'}) if src.name!='desktop.c']
    (tmp_path/'image.bin').write_bytes((out/'image.bin').read_bytes())
    build_fixture(tmp_path,compiler,runtime,units,'w64_faults.c')
    subprocess.run([tmp_path/'test.exe'],cwd=tmp_path,check=True,timeout=30)
    data=(tmp_path/'state.bin').read_bytes()
    print(compiler,len(data),hashlib.sha256(data).hexdigest())
    if not results:
        results.append(data)
    assert data==results[0]


def build_fixture(tmp_path,compiler,runtime,units,source):
    args=['/D_CRT_SECURE_NO_WARNINGS','/DW64_PORT','/DWIN32_LEAN_AND_MEAN','/DW64_FH4','/MT',
          *(f'/I{d}' for d in build.INCLUDES),*runtime,*build.KERNELS,*units,
          Path(__file__).with_name(source)]
    (tmp_path/'test.rsp').write_text('\n'.join(f'"{x}"' for x in args))
    ver='14.44' if compiler=='clang-cl' else compiler
    tool=gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler=='clang-cl' else 'cl'
    vc=gate.VS/'Auxiliary/Build/vcvars64.bat'
    cmd=(f'set "PATH={gate.INSTALLER};%PATH%" && call "{vc}" -vcvars_ver={ver} >nul && '
         f'"{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 /fp:strict /O2 @test.rsp '
         '/Fe:test.exe /link /WX shell32.lib ole32.lib normaliz.lib user32.lib gdi32.lib')
    subprocess.run(cmd,shell=True,cwd=tmp_path,check=True,timeout=240)
