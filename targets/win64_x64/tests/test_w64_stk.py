"""Only synthetic PE inputs. Compile translated C, never load either input with Windows."""
from pathlib import Path
from struct import pack_into
import json
import os
import subprocess
import sys
import pytest

TARGET = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TARGET),str(TARGET/'port/tools'),str(TARGET/'tests')]
from test_pe64 import fixture, OPT
from gen_win64_x64 import generate
from imports64 import resolve
import w64_build as build
import validate as gate


def companion(path):
    raw = fixture()
    for i in (1,10,13):
        pack_into('<II',raw,OPT+112+8*i,0,0)
    pack_into('<I',raw,OPT+240+40+36,0xc0000040)
    pack_into('<I',raw,OPT+112+8*5+4,20)
    pack_into('<II6H',raw,0x2060,0x2000,20,0xa080,0xa0a0,0xa0a8,0xa0b0,0xa0b8,0xa0d0)
    # DllMain returns true and records the reason. TLS callback increments a counter.
    raw[0x1000:0x100c]=bytes.fromhex('8915 ea100000 b801000000 c3')
    raw[0x1200:0x1207]=bytes.fromhex('ff05 ee0e0000 c3')
    # Export abc reads relocated TLS via GS and returns the relocated function address.
    code=bytes.fromhex('65488b042558000000 488b00 488b00 c3')
    raw[0x1300:0x1300+len(code)]=code
    path.write_bytes(raw)


# Freestanding GNU x64 C++ guest. Provide the allocator and SEH raise/resume ABI
# locally. Clang emits the actual call-site tables, destructor and catch handler.
CPP=r'''
extern "C" __declspec(dllimport) void RaiseException(unsigned,unsigned,unsigned,void*);
extern "C" __declspec(dllimport) unsigned long long abc();
static unsigned long long object[40];
extern "C" void *__cxa_allocate_exception(unsigned long long){return &object[24];}
extern "C" void __cxa_throw(void*,void* type,void*){
 object[6]=(unsigned long long)type;
 object[16]=0x474e5543432b2b00ull;
 void *p=&object[16]; RaiseException(0x20474343,0,1,&p);__builtin_trap();
}
extern "C" void _Unwind_Resume(void *p){RaiseException(0x22474343,0,1,&p);__builtin_trap();}
extern "C" void *__cxa_begin_catch(void *p){return ((void **)p)[-1];}
extern "C" void __cxa_end_catch(){}
extern "C" int __gxx_personality_seh0(){return 0;}
extern "C" int _ZTIi=0;
static volatile int trace;
struct Scope {~Scope(){trace=trace*10+1;}};
__attribute__((noinline)) static void boom(){throw 37;}
__attribute__((noinline)) static void inner(){Scope s; boom();}
extern "C" unsigned long long entry(){
 try {inner();}catch(int v){trace=trace*100+v;}
 return abc()+trace;
}
'''

C=r'''
#include "w64.h"
#include <assert.h>
#include <wchar.h>
static int shown,heard;
static void show(Machine *m)
{
    assert(m->d.width==32 && m->d.height==24);
    assert(GET(m->d.framebuffer+3068,4)==0xffff0000);
    shown++;
}
static void audio(Machine *m,const s16 *data,u32 n)
{
    assert(m->d.rate==48000 && n==2 && data[0]==123 && data[1]==-123);
    ++heard;
}
static u64 svc(Machine *m,Service fn,const char *name,u64 a,u64 b,u64 c,u64 d)
{
    m->cpu.rcx=a;m->cpu.rdx=b;m->cpu.r8=c;m->cpu.r9=d;
    return fn(m,name);
}
#define GL(n,a,b,c,d) svc(m,w_opengl,n,a,b,c,d)
#define METHOD(o,k,b,c,d) w_call(m,GET(GET(o,8)+8*(k),8),o,b,c,d)
static void render(Machine *m)
{
    m->gl_service=w_opengl;m->present=show;
    PUT(m->cpu.rsp+40,8,24);
    assert(GL("SDL_CreateWindow",0,0,0,32));
    assert(GL("ChoosePixelFormat",1,0,0,0)==1 && GL("SetPixelFormat",1,1,0,0));
    u64 context=GL("wglCreateContext",1,0,0,0);
    assert(context && context<ARENA64 && !GL("wglMakeCurrent",1,context+1,0,0));
    assert(GL("wglMakeCurrent",1,context,0,0));
    u64 sym=w_copy(m,"glClear",8);
    u64 clear=GL("wglGetProcAddress",sym,0,0,0);
    assert(clear>=PROC64 && clear==GL("SDL_GL_GetProcAddress",sym,0,0,0));
    assert(!GL("wglGetProcAddress",w_copy(m,"glUnknown",10),0,0,0));
    m->cpu.ymm[0].d[0]=m->cpu.ymm[3].d[0]=0x3f800000;
    m->cpu.ymm[1].d[0]=m->cpu.ymm[2].d[0]=0;
    GL("glClearColor",0,0,0,0);
    u8 *buf=malloc(w_size(m));assert(buf);w_snapshot(m,buf,0);
    for(int j=0;j<2;j++){
        w_call(m,clear,0x4000,0,0,0);
        for(u32 i=1;i<=60;i++){
            m->d.ms+=1;
            assert(GL("SwapBuffers",1,0,0,0));
            assert(m->d.ms==(50*i+2)/3);
        }
        m->d.ms+=150;
        assert(GL("SwapBuffers",1,0,0,0) && m->d.ms==1151);
        assert(GL("SwapBuffers",1,0,0,0) && m->d.ms==1168);
        assert(GL("wglMakeCurrent",0,0,0,0));
        assert(!GL("wglGetCurrentContext",0,0,0,0));
        w_snapshot(m,buf,1);
        assert(GL("wglGetCurrentContext",0,0,0,0)==context && !m->d.frames);
    }
#ifdef W64_GL
    GL("glEnable",0xbe2,0,0,0);
    GL("glPushAttrib",0x2000,0,0,0);
    GL("glDisable",0xbe2,0,0,0);
    GL("glDisable",0xbe2,0,0,0);
    assert(!GL("glIsEnabled",0xbe2,0,0,0));
    GL("glPopAttrib",0,0,0,0);
    assert(GL("glIsEnabled",0xbe2,0,0,0));
    GL("glDisable",0xbe2,0,0,0);
    assert(!GL("glIsEnabled",0xbe2,0,0,0));
    GL("glGetError",0,0,0,0);
    GL("glBegin",4,0,0,0);
    GL("glDisable",0xbe2,0,0,0);
    GL("glEnd",0,0,0,0);
    assert(GL("glGetError",0,0,0,0)==0x502);
    for(int j=0;j<2;j++){
        GL("glDepthFunc",0xdead,0,0,0);
        assert(GL("glGetError",0,0,0,0)==0x500);
    }
#endif
    assert(GL("wglDeleteContext",context,0,0,0));
    assert(!GL("wglMakeCurrent",1,context,0,0));
    free(buf);assert(shown==124);
}
static void endpoint(Machine *m)
{
    static const u32 guid[]={0xbcde0395,0x467ce52f,0x57c43d8e,0x2e699192};
    u64 ids=w_copy(m,guid,16),out=w_alloc(m,64);
    m->audio_service=w_audio;m->output=audio;
    PUT(out+8,4,0xa95664d2);PUT(m->cpu.rsp+40,8,out);
    assert(!svc(m,w_audio,"CoCreateInstance",ids,0,1,out+8));
    u64 enumerator=GET(out,8);
    assert(!METHOD(enumerator,4,0,1,out));
    u64 dev=GET(out,8);
    PUT(out+8,4,0x1cb9ad4c);
    u64 fn=GET(GET(dev,8)+24,8);
    m->cpu.rip=fn;PUT(m->cpu.rsp,8,0);
    m->cpu.rcx=dev;m->cpu.rdx=out+8;
    w_step(m);assert(!m->cpu.rax);
    u64 client=GET(out,8);
    assert(!METHOD(client,8,out,0,0));
    PUT(m->cpu.rsp,8,0);PUT(m->cpu.rsp+48,8,GET(out,8));
    m->cpu.rip=GET(GET(client,8)+24,8);m->cpu.rcx=client;m->cpu.rdx=0;
    w_step(m);assert(!m->cpu.rax);
    PUT(out+8,4,0xf294acfc);
    assert(!METHOD(client,14,out+8,out,0));
    u64 sink=GET(out,8);
    assert(!METHOD(client,10,0,0,0));
    assert(!METHOD(sink,3,2,out,0));
    const float pair[]={123/32768.0f,-123/32768.0f}; /* The shared format is float. */
    memcpy(M(GET(out,8),8),pair,8);
    assert(!METHOD(sink,4,2,0,0) && heard==1);
}
#ifdef W64_GL
#include "w64_live_gl.h"
#endif
int main(void)
{
    static Machine state;
    Machine *m=&state;
    u8 *image=malloc(program.length);
    FILE *f=fopen("image.bin","rb");
    assert(f && fread(image,1,program.length,f)==program.length);fclose(f);
    assert(w_load(m,&program,image,program.base));free(image);
    assert(program.nmod==2);
    u64 semaphore=svc(m,w_core,"CreateSemaphoreW",0,0,1,0);
    m->working=1;
    assert(svc(m,w_core,"WaitForSingleObject",semaphore,0xffffffff,0,0)==258);
    assert(m->yielded==3 && m->d.jobs[0].wake==0);
    m->working=m->yielded=0;
    assert(svc(m,w_core,"ReleaseSemaphore",semaphore,1,0,0));
    assert(!svc(m,w_core,"WaitForSingleObject",semaphore,0xffffffff,0,0));
    assert(svc(m,w_core,"WaitForSingleObject",semaphore,0,0,0)==258);
    u64 dir=w_copy(m,L"data",10),parent=w_copy(m,L"..",6),buf=w_alloc(m,128);
    assert(svc(m,w_core,"_wchdir",parent,0,0,0)==BAD64);
    assert(!svc(m,w_core,"_wchdir",dir,0,0,0));
    assert(svc(m,w_core,"_wgetcwd",buf,64,0,0)==buf);
    assert(!wcscmp(w_wide(m,buf),L"G:\\data"));
    assert(!svc(m,w_core,"_wchdir",parent,0,0,0));
    assert(svc(m,w_core,"_getcwd",buf,64,0,0)==buf && !strcmp(STR(buf),"G:\\"));
    u64 folder=w_copy(m,L"./data/",16);
    assert(svc(m,w_core,"_wfullpath",buf,folder,64,0)==buf);
    assert(!wcscmp(w_wide(m,buf),L"G:\\data\\"));
    assert(!svc(m,w_core,"strncmp",0,0,0,0));
    u64 block=w_alloc(m,16);
    memset(M(block,16),'A',16);
    assert(!svc(m,w_core,"strncmp",block,block,16,0));
    assert(svc(m,w_core,"strncpy",buf,block,16,0)==buf);
    assert(!memcmp(R(buf,16),R(block,16),16));
    u64 dll=m->base+program.modules[0].offset;
    assert(dll>m->base && GET(dll+0x2080,8)==dll+0x1100);
    const char plugin[]=".\\mods.v1/X",literal[]="x.",explicit_name[]="x.DLL.";
    assert(svc(m,w_core,"LoadLibraryA",w_copy(m,plugin,sizeof plugin),0,0,0)==dll);
    assert(!svc(m,w_core,"LoadLibraryA",w_copy(m,literal,sizeof literal),0,0,0));
    assert(svc(m,w_core,"GetModuleHandleA",w_copy(m,explicit_name,sizeof explicit_name),0,0,0)==dll);
    assert(w_lookup(m,dll,5)==dll+0x1300);
    assert(w_lookup(m,dll,w_copy(m,"abc",4))==dll+0x1300);
    assert(GET(m->base+program.bindings->slot,8)==dll+0x1300);
    u64 memory=w_alloc(m,48);
    assert(svc(m,w_core,"VirtualQuery",dll+0x1300,memory,48,0)==48);
    assert(GET(memory,8)==dll+0x1000 && GET(memory+8,8)==dll && GET(memory+24,8)==0x1000);
    assert(GET(memory+36,4)==0x20 && GET(memory+40,4)==0x1000000);
    w_boot(m);assert(GET(dll+0x20f0,4)==1 && GET(dll+0x20f4,4)==1);
    u64 saved=m->cpu.rip,ctx=w_alloc(m,1300);
    u64 row=svc(m,w_core,"RtlLookupFunctionEntry",saved,ctx+1240,0,0);
    assert(row && GET(ctx+1240,8)==m->base);
    u64 stack=w_alloc(m,256);
    PUT(ctx+152,8,stack);PUT(stack+40,8,1234);
    m->cpu.rsp-=128;
    PUT(m->cpu.rsp+40,8,ctx);PUT(m->cpu.rsp+48,8,ctx+1248);
    PUT(m->cpu.rsp+56,8,ctx+1256);PUT(m->cpu.rsp+64,8,0);
    assert(svc(m,w_core,"RtlVirtualUnwind",3,m->base,saved+5,row));
    assert(GET(ctx+248,8)==1234 && GET(ctx+152,8)==stack+48 && GET(ctx+1256,8)==stack);
    m->cpu.rsp+=128;
    u8 *snap=NULL;
    for(int j=0;j<2;j++){
        for(int k=0;k<100 && m->cpu.rip && !m->stopped;k++){
            w_step(m);
            if(!snap && GET(STACK64+0x800,8)){
                snap=malloc(w_size(m));assert(snap);w_snapshot(m,snap,0);
            }
        }
        assert(snap && !m->cpu.trap && !m->stopped && m->cpu.rax==dll+0x1100+137);
        w_snapshot(m,snap,1);
    }
    free(snap);m->cpu.rsp=STACK64-256;
    u64 job=w_spawn(m,dll+0x1300,0);
    w_schedule(m,64);
    assert(GET(job+8,8)==dll+0x1100 && GET(dll+0x20f4,4)==3);
    /* Direct target transfer runs through the guest unwind service. */
    PUT(m->cpu.rsp,8,saved+5);
    u64 sp=m->cpu.rsp;PUT(sp+40,8,ctx);
    assert(svc(m,w_core,"RtlUnwindEx",sp+8,dll+0x1300,0,0x1234)==0x1234);
    assert(m->cpu.rip==dll+0x1300 && m->cpu.rsp==sp+8 && !m->stopped);
    assert(GET(ctx+152,8)==sp+8);
    render(m);endpoint(m);
#ifdef W64_GL
    offscreen_test(m);
#endif
    w_destroy(m);return 0;
}
'''


@pytest.mark.parametrize('compiler,rtl_resume',[(cc,False) for cc in gate.COMPILERS]+[('14.44',True)])
def test_live(tmp_path,compiler,rtl_resume):
    ll=gate.VS/'Tools/Llvm/x64/bin'
    def run(*args):
        subprocess.run(args,cwd=tmp_path,check=True,timeout=60)
    guest=CPP
    exports='RaiseException'
    if rtl_resume:
        exports+='\nRtlUnwindEx'
        guest='extern "C" __declspec(dllimport) void RtlUnwindEx(void*,void*,void*,void*,void*,void*);\n'+guest
        guest=guest.replace('RaiseException(0x22474343,0,1,&p);',
            'unsigned long long r[19]={0x120474343ull,0,0,4,(unsigned long long)p};'
            'RtlUnwindEx(0,0,r,p,0,0);')
    (tmp_path/'guest.cpp').write_text(guest)
    for lib,symbol in [('kernel32',exports),('x','abc')]:
        (tmp_path/f'{lib}.def').write_text(f'LIBRARY {lib}.dll\nEXPORTS\n{symbol}\n')
        run(ll/'lld-link.exe','/lib',f'/def:{lib}.def','/machine:x64',f'/out:{lib}.lib')
    run(ll/'clang++.exe','--target=x86_64-w64-windows-gnu','-O1','-fexceptions','-fseh-exceptions',
        '-c','guest.cpp','-o','guest.obj')
    run(ll/'lld-link.exe','/entry:entry','/subsystem:console','/nodefaultlib','/out:guest.bin',
        'guest.obj','kernel32.lib','x.lib')
    companion(tmp_path/'x.dll')
    gen=tmp_path/'gen'
    with pytest.raises(ValueError,match='unresolved import'):
        generate(tmp_path/'guest.bin',tmp_path/'missing')
    info=generate(tmp_path/'guest.bin',gen,guest_dir=tmp_path)
    assert len(info['modules'])==2 and sum(s['pack']=='guest' for s in info['imports'])==1
    build.plan(gen,tmp_path/'out/synthetic.exe')
    assert not info['unresolved'] and not info['hook_count']
    assert all(len((gen/u).read_text().splitlines())<=400 for u in info['units'])
    (gen/'assets/data').mkdir(parents=True)
    (gen/'harness.c').write_text(C)
    packs=('core','audio','opengl','net','gdi')
    sources=[p for p in build.pack_sources(packs) if p.name!='desktop.c']
    args=['/D_CRT_SECURE_NO_WARNINGS','/DW64_PORT','/DWIN32_LEAN_AND_MEAN','/MT',
          *(f'/I{p}' for p in build.INCLUDES),*sources,*build.KERNELS,*gen.glob('*.c')]
    if os.environ.get('W64_TEST_GL'):
        import gl_codegen
        gl_codegen.generate(gen)
        args.extend(['/DW64_GL',f'/I{gen}',f'/I{Path(__file__).parent}',f'/I{build.RUNTIME}/opengl'])
    (gen/'fixture.rsp').write_text('\n'.join(f'"{x}"' for x in args))
    ver='14.44' if compiler=='clang-cl' else compiler
    tool=ll/'clang-cl.exe' if compiler=='clang-cl' else next(
        (gate.VS/'Tools/MSVC').glob(ver+'*/bin/Hostx64/x64/cl.exe'))
    cmd=(f'set "PATH={gate.INSTALLER};%PATH%" && call "{gate.VS}/Auxiliary/Build/vcvars64.bat" -vcvars_ver={ver} >nul && '
         f'"{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 /fp:strict /O1 @fixture.rsp /Fe:fixture.exe /link shell32.lib ole32.lib')
    if os.environ.get('W64_TEST_GL'):
        cmd+=' opengl32.lib user32.lib gdi32.lib d3d11.lib'
    subprocess.run(cmd,shell=True,check=True,cwd=gen)
    subprocess.run([gen/'fixture.exe'],cwd=gen,check=True,timeout=30)


@pytest.mark.parametrize('dll,api,pack',[('SDL2','SDL_RenderPresent','sdl2'),
    ('SDL3','SDL_Vulkan_LoadLibrary','sdl3'),('SDL2','SDL_GL_GetProcAddress','opengl')])
def test_isolation(tmp_path,dll,api,pack):
    gl=pack=='opengl'
    pairs=[(dll,api)]
    if gl:
        pairs.extend([('ole32','CoCreateInstance'),('USER32','PeekMessageW'),('DNSAPI','DnsQuery_W')])
    if pack=='sdl3':
        pairs.append(('vulkan-1','vkCreateInstance'))
    slots=[dict(dll=d,name=n,pack=resolve(d,n,gl)) for d,n in pairs]
    meta=dict(imports=slots,hook_count=0,addons='off',refused=0,units=['program.c'])
    (tmp_path/'port.json').write_text(json.dumps(meta))
    build.plan(tmp_path,tmp_path/'test.exe')
    linked={Path(s.strip('"')).parent.name for s in (tmp_path/'link.rsp').read_text().splitlines()[2:]}
    assert linked=={'obj_base','obj_w64','obj_core'}|{'obj_'+s['pack'] for s in slots}
