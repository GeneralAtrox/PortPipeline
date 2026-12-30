"""Freestanding MSVC PE as data. Only execute the translated fixture and WARP."""
import json
from pathlib import Path
from struct import pack_into, unpack_from
import subprocess
import sys

import pytest

TARGET=Path(__file__).resolve().parents[1]
sys.path[:0]=[str(TARGET),str(TARGET/'port/tools'),str(TARGET/'tests')]
from gen_win64_x64 import generate
from imports64 import resolve
from winx64.pe import PE
import w64_build as build
import validate as gate

CPP=r'''
extern "C" __declspec(dllimport) void RaiseException(unsigned,unsigned,unsigned,void*);
extern "C" __declspec(dllimport) void *GetProcAddress(void*,const char*);
extern "C" char __ImageBase;
extern "C" void _CxxThrowException(void* obj,_ThrowInfo* info) noexcept(false){
    void *args[]={(void*)0x19930520,obj,(void*)info,&__ImageBase};
    RaiseException(0xe06d7363,1,4,args);
}
extern "C" int __CxxFrameHandler4(){return 0;}
class type_info {public: virtual ~type_info();};
type_info::~type_info(){}
void operator delete(void*,unsigned __int64) noexcept {}
static volatile int trace;
struct Scope {~Scope(){trace=trace*10+1;}};
__declspec(noinline) void boom(){throw 37;}
#define EXPORT extern "C" __declspec(dllexport)
EXPORT __declspec(noinline) void inner(){Scope s; boom();}
extern "C" int entry(){
    try {inner();} catch(double){trace=-1;} catch(int v){trace=trace*100+v;}
    return trace;
}
EXPORT void *probe(void *m){return GetProcAddress(m,"D3D11CreateDevice");}
EXPORT const char libs[]="XInput1_4.dll\0XInputGetState\0d3d11.dll\0dxgi.dll\0CreateDXGIFactory1";
extern "C" unsigned __int64 __readgsqword(unsigned long);
#pragma intrinsic(__readgsqword)
EXPORT volatile unsigned index=99;
EXPORT unsigned counts[4]={};
static unsigned *slot(){return ((unsigned **)__readgsqword(0x58))[index];}
EXPORT void callback(void *,unsigned reason,void *){
    counts[reason]++;
    *slot()+=reason;
}
EXPORT unsigned worker(){return *slot();}
static unsigned initial=40;
static void *callbacks[]={(void*)callback,0};
struct TLS {void *begin,*end;volatile unsigned *id;void **list;unsigned zero,flags;};
extern "C" const TLS _tls_used={&initial,&initial+1,&index,callbacks,4,0};
'''


def chain(path, symbol="inner"):
    """Split the synthetic inner function at its call. Only the parent has EH data."""
    raw=bytearray(path.read_bytes())
    p=PE(raw)
    start=p.exports[symbol]
    info=p.unwind[start]
    cut=start+info.prologue
    if symbol=='inner':
        assert p.handlers[start].kind=='fh4' and p.buf[cut]==0xe8
    assert start<cut<info.end
    opt=unpack_from('<I',raw,60)[0]+24
    rva,size=p.dirs[3]
    for j in range(len(p.sections)):
        section=opt+240+j*40
        if unpack_from('<I',raw,section+12)[0]==rva:
            length,pos=unpack_from('<II',raw,section+16)
            break
    assert size+28<=length
    i=pos+12*p.starts.index(start)
    raw[i+24:pos+size+12]=raw[i+12:pos+size]
    pack_into('<I',raw,i+4,cut)
    pack_into('<3I',raw,i+12,cut,info.end,rva+size+12)
    pack_into('<I',raw,pos+size+12,33)
    raw[pos+size+16:pos+size+28]=raw[i:i+12]
    pack_into('<I',raw,opt+112+24+4,size+12)
    pack_into('<I',raw,section+8,size+28)
    assert PE(raw).unwind[cut].chain[0]==start
    path.write_bytes(raw)


C=r'''
#include <assert.h>
#include "present.h"
#include "w64.h"
GfxState g_gfx;
int g_work_on;
u64 g_work_now[WC_N];
static int locked;
void gfx_lock(void){assert(!locked);locked=1;}
void gfx_unlock(void){assert(locked);locked=0;}
#define METHOD(o,k,b,c,d) w_call(m,GET(GET(o,8)+8*(k),8),o,b,c,d)
static u64 symbol(Machine *m,const char *key)
{
    return w_lookup(m,m->base,w_copy(m,key,strlen(key)+1));
}
static u64 load(Machine *m,const char *dll,const char *sym)
{
    u64 mod=w_module(m,w_copy(m,dll,strlen(dll)+1));
    assert(mod && !w_lookup(m,mod,w_copy(m,"bad",4)));
    return w_lookup(m,mod,w_copy(m,sym,strlen(sym)+1));
}
static void render(Machine *m)
{
    u64 create=load(m,"D3D11.DLL","D3D11CreateDevice");
    u64 dxgi=load(m,"dxgi.dll","CreateDXGIFactory1");
    u64 input=load(m,"xinput1_4.dll","XInputGetState");
    assert(input && w_call(m,input,0,0,0,0)==1167);
    assert(create && dxgi && !load(m,"dxgi.dll","D3D11CreateDevice"));
    u64 p=w_alloc(m,256),desc=p+96,color=p+192;
    assert(!w_call(m,dxgi,0,p,0,0));
    u64 factory=GET(p,8);
    /* Stack arguments for the Win64 D3D11CreateDevice entry point. */
    m->cpu.rsp-=128;
    u64 sp=m->cpu.rsp;
    PUT(sp,8,0);PUT(sp+40,8,0);PUT(sp+48,8,0);PUT(sp+56,8,7);
    PUT(sp+64,8,p+8);PUT(sp+72,8,p+16);PUT(sp+80,8,p+24);
    m->cpu.rcx=0;m->cpu.rdx=5;m->cpu.r8=m->cpu.r9=0;m->cpu.rip=create;
    w_step(m);
    assert(!m->cpu.rax && m->gpu && GET(p+16,4)==0xb000);
    u64 device=GET(p+8,8),ctx=GET(p+24,8);
    PUT(desc,4,32);PUT(desc+4,4,24);PUT(desc+16,4,28);PUT(desc+28,4,1);
    assert(!METHOD(factory,10,device,desc,p+32));
    u64 chain=GET(p+32,8);
    assert(!METHOD(chain,9,0,0,p+40));
    assert(!METHOD(device,9,GET(p+40,8),0,p+48));
    u64 view=GET(p+48,8);
    PUT(color,4,0x3f800000);PUT(color+12,4,0x3f800000);
    assert(!METHOD(ctx,50,view,color,0));
    u8 *snap=malloc(w_size(m));assert(snap);w_snapshot(m,snap,0);
    for(int j=0;j<2;j++){
        assert(!METHOD(chain,8,0,0,0));
        assert(m->posted && m->d.frames==1 && m->d.draws==0);
        for(int i=0;i<768;i++) assert(GET(m->d.framebuffer+4*i,4)==0xffff0000);
        PUT(color,4,0);PUT(color+8,4,0x3f800000);
        assert(!METHOD(ctx,50,view,color,0) && !METHOD(chain,8,0,0,0));
        assert(GET(m->d.framebuffer,4)==0xff0000ff);
        w_snapshot(m,snap,1);assert(!m->cpu.trap && m->gpu);
    }
    free(snap);
}
int main(void)
{
    Machine machine,*m=&machine;
    u8 *image=malloc(program.length);
    FILE *f=fopen("image.bin","rb");
    assert(f && image && fread(image,1,program.length,f)==program.length);
    fclose(f);assert(w_load(m,&program,image,program.base));free(image);
    w_boot(m);
    u64 counts=symbol(m,"counts"),worker=symbol(m,"worker");
    assert(GET(symbol(m,"index"),4)==0 && GET(counts+4,4)==1);
    assert(w_call(m,worker,0,0,0,0)==41);
    u64 job=w_spawn(m,worker,0);w_schedule(m,64);
    assert(GET(job+8,8)==42 && GET(counts+8,4)==1 && GET(counts+12,4)==1);
    assert(w_call(m,worker,0,0,0,0)==41);
    for(int i=0;i<128 && m->cpu.rip && !m->stopped;i++) w_step(m);
    assert(!m->cpu.rip && !m->cpu.trap && !m->stopped && m->cpu.rax==137);
    assert(SUCCEEDED(D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_WARP,NULL,0,NULL,0,
                     D3D11_SDK_VERSION,&g_gfx.dev,NULL,&g_gfx.ctx)));
    render(m);assert(!locked);w_notify(m,0);assert(GET(counts,4)==1);
    w_destroy(m);
    ID3D11DeviceContext_Release(g_gfx.ctx);
    ID3D11Device_Release(g_gfx.dev);return 0;
}
'''


@pytest.mark.parametrize('compiler',gate.COMPILERS)
def test_fh4_tls_warp(tmp_path,compiler):
    (tmp_path/'guest.cpp').write_text(CPP)
    vc=gate.VS/'Auxiliary/Build/vcvars64.bat'
    def run(command,version,cwd):
        cmd=f'set "PATH={gate.INSTALLER};%PATH%" && call "{vc}" -vcvars_ver={version} >nul && {command}'
        subprocess.run(cmd,cwd=cwd,shell=True,check=True,timeout=90)
    run('cl /nologo /GS- /EHs /O1 /Zl guest.cpp /link kernel32.lib /nodefaultlib '
        '/entry:entry /subsystem:console /include:_tls_used /out:guest.bin','14.44',tmp_path)
    image=tmp_path/'guest.bin'
    chain(image)
    gen=tmp_path/'gen'
    info=generate(image,gen)
    assert info['modules'][0]['fh4'] and info['modules'][0]['callbacks']
    assert len(info['dynamic'])==3
    groups,_=build.plan(gen,tmp_path/'out/fixture.exe')
    assert set(groups)=={'base','core','w64','eh','d3d11','ui'}
    (gen/'test.c').write_text(C)
    args=['/D_CRT_SECURE_NO_WARNINGS','/DW64_PORT','/DWIN32_LEAN_AND_MEAN','/DW64_FH4','/MT',
          *(f'/I{p}' for p in build.INCLUDES),*groups['w64'],gen/'test.c',
          *(s for s in build.sources(gen) if s.name!='desktop.c')]
    (gen/'test.rsp').write_text('\n'.join(f'"{x}"' for x in args))
    tool=gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler=='clang-cl' else 'cl'
    run(f'"{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 /fp:strict /O1 @test.rsp '
        '/Fe:fixture.exe /link d3d11.lib shell32.lib','14.44' if compiler=='clang-cl' else compiler,gen)
    subprocess.run([gen/'fixture.exe'],cwd=gen,check=True,timeout=30)


def test_late_binding_and_isolation(tmp_path):
    for dll,sym in [('sdl2','SDL_RenderPresent'),('vulkan-1','vkCreateInstance'),
                    ('sdl2','SDL_GL_GetProcAddress'),('gdi32','SwapBuffers')]:
        slot=dict(dll=dll,name=sym,pack=resolve(dll,sym,sym.startswith('SDL_GL')))
        info=dict(imports=[slot],hook_count=0,addons='off',refused=0,units=[])
        manifest=tmp_path/'port.json'
        manifest.write_text(json.dumps(info))
        assert 'd3d11' not in build.groups(tmp_path)
    info['dynamic']=[dict(dll='dxgi.dll',name='CreateDXGIFactory1',pack='d3d11')]
    manifest.write_text(json.dumps(info))
    assert 'd3d11' in build.groups(tmp_path)
    for dll,sym,pack in [('kernel32','EncodePointer','winapi'),('user32','GetClientRect','ui'),
                         ('ws2_32',151,'net'),('ole32','CoCreateInstance','audio')]:
        assert resolve(dll,sym)==pack
    info['dynamic'][0]['name']='D3D11CreateDevice'
    manifest.write_text(json.dumps(info))
    with pytest.raises(ValueError):
        build.groups(tmp_path)


def test_backward_shared_tail(tmp_path):
    """Two FH4-style leaf thunks enter a shared tail below both starts."""
    from test_pe64 import fixture, OPT
    raw=fixture()
    for i in (0,1,10,13):
        pack_into('<II',raw,OPT+112+8*i,0,0)
    raw[0x1000:0x100b]=bytes.fromhex('e8 fb040000 e8 06050000 c3')
    for start in (0x1500,0x1510):
        pack_into('<Bi',raw,start,0xe9,0x1480-start-5)
    raw[0x1480]=0xc3
    path=tmp_path/'leaf.bin'
    path.write_bytes(raw)
    gen=tmp_path/'gen'
    generate(path,gen)
    declarations=[line for p in gen.glob('unit_*.c')
                  for line in p.read_text().splitlines() if line.startswith('X64_PART x64_')]
    assert len(declarations)==len(set(declarations))
    assert sum('140001480' in d for d in declarations)==2
