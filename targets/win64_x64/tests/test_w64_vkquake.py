"""Synthetic guest only. Optional SDK path exercises the same offscreen clear on an ICD."""
import json
import os
from pathlib import Path
import subprocess
import sys
import pytest

TARGET = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TARGET), str(TARGET/'port/tools')]
import validate as gate
import w64_build as build
from imports64 import resolve
from gen_win64_x64 import service_name


@pytest.mark.parametrize('modern',[False,True])
def test_link_plan(tmp_path,modern):
    data = [('KERNEL32','Sleep')]
    if modern:
        data += [('SDL3','SDL_Vulkan_LoadLibrary'),('vulkan-1','vkCreateDevice'),
                 ('libxmp','xmp_create_context'),('libcurl-x64',6),('WS2_32',6),
                 ('USER32','MessageBoxA'),('WINMM','timeBeginPeriod')]
        want = {'core','sdl3','vulkan','codecs','net'}
    else:
        data += [('SDL2','SDL_RenderPresent'),('SDL2_net','SDLNet_Init'),
                 ('USER32','GetDC'),('WINMM','midiStreamOpen')]
        want = {'core','sdl2','net','gdi','winmm'}
    slots = [dict(dll=d+'.dll',name=n,pack=resolve(d+'.dll',n)) for d,n in data]
    meta = dict(imports=slots,hook_count=0,addons='off',refused=0,units=['program.c'])
    path = tmp_path/'port.json'
    path.write_text(json.dumps(meta))
    exe = tmp_path/'w64_run.exe'
    build.build(tmp_path,exe,None,plan_only=True)
    lines = (tmp_path/'link.rsp').read_text().splitlines()[2:]
    linked = {Path(s.strip('"')).parent.name.removeprefix('obj_') for s in lines}
    assert linked==want|{'base','w64'}
    assert not any('headless.obj' in s for s in lines)
    if modern:
        assert service_name(slots[4])!=service_name(slots[5])
    slots[1]['pack']='core'
    path.write_text(json.dumps(meta))
    with pytest.raises(ValueError):
        build.plan(tmp_path,exe)
    with pytest.raises(ValueError):
        resolve('libcurl-x64.dll',999)


C = r'''
#include "w64.h"
#include <assert.h>

static u64 invoke(Machine *m,const char *name,u64 a,u64 b,u64 c,u64 d)
{
    m->cpu.rcx=a;m->cpu.rdx=b;m->cpu.r8=c;m->cpu.r9=d;
    return !strncmp(name,"SDL_",4)?w_sdl3(m,name):w_vulkan(m,name);
}
#define CALL(n,a,b,c,d) invoke(m,n,a,b,c,d)
#define WORD(x) w_copy(m,&(x),sizeof(x))
static u32 shown,heard;
static void frame(Machine *m)
{
    assert(m->d.width==32 && m->d.height==24);
    for(u64 i=0;i<32*24;i++) assert(GET(m->d.framebuffer+4*i,4)==0xffff0000u);
    shown++;
}
static void sound(Machine *m,const s16 *samples,u32 n)
{
    assert(m->d.rate==48000 && n==800 && samples[0]==0x1234 && samples[1]==-0x1234);heard++;
}
static X64_PART callback(X64Cpu *cpu)
{
    Machine *m=cpu->context;
    assert(A(0)==m->d.user && A(1)==m->d.stream && A(2)==3200 && A(3)==3200);
    assert(CALL("SDL_PutAudioStreamData",A(1),m->d.user,3200,0));
    cpu->rip=xpop(cpu,8);
}
static void mapped(Machine *m,u64 phys,u64 dev)
{
    u64 info=w_alloc(m,64),out=w_alloc(m,520);
    PUT(info,4,12);PUT(info+24,8,4096);PUT(info+32,4,1);
    assert(!CALL("vkCreateBuffer",dev,info,0,out));
    u64 buffer=GET(out,8);assert(buffer && buffer<ARENA64);
    assert(!CALL("vkGetBufferMemoryRequirements",dev,buffer,out,0));
    u64 size=GET(out,8),mask=GET(out+16,4);
    assert(size>=4096 && mask);
    assert(!CALL("vkGetPhysicalDeviceMemoryProperties",phys,out,0,0));
    u32 i=0;
    for(;i<GET(out,4);i++) if((mask&(1ull<<i)) && (GET(out+4+8ull*i,4)&6)==6) break;
    assert(i<GET(out,4));
    PUT(info,4,5);PUT(info+16,8,size);PUT(info+24,4,i);
    assert(!CALL("vkAllocateMemory",dev,info,0,out));
    u64 memory=GET(out,8);assert(memory && memory!=buffer && memory<ARENA64);
    assert(!CALL("vkBindBufferMemory",dev,buffer,memory,0));
    PUT(m->cpu.rsp+40,8,0);PUT(m->cpu.rsp+48,8,out);
    assert(CALL("vkMapMemory",dev,buffer,0,size));
    assert(!CALL("vkMapMemory",dev,memory,0,size));
    u64 view=GET(out,8);assert(view>=HEAP64 && view+size<=m->d.brk);
    PUT(view,4,0x5123abcd);
    assert(!CALL("vkUnmapMemory",dev,memory,0,0));
    assert(!CALL("vkMapMemory",dev,memory,0,BAD64));
    assert(GET(GET(out,8),4)==0x5123abcd);
    assert(!CALL("vkUnmapMemory",dev,memory,0,0));
    assert(!CALL("vkDestroyBuffer",dev,buffer,0,0));
    assert(!CALL("vkFreeMemory",dev,memory,0,0));
}
static void clear(Machine *m,u64 cmd,u64 image,u64 queue)
{
    u64 info=w_alloc(m,32),bar=w_alloc(m,72),color=w_alloc(m,16),sub=w_alloc(m,72);
    PUT(info,4,42);
    assert(!CALL("vkBeginCommandBuffer",cmd,info,0,0));
    PUT(bar,4,45);PUT(bar+20,4,0x1000);PUT(bar+28,4,1);PUT(bar+32,8,BAD64);
    PUT(bar+40,8,image);PUT(bar+48,4,1);PUT(bar+56,4,1);PUT(bar+64,4,1);
    u64 stack=m->cpu.rsp;
    for(int i=4;i<=9;i++) PUT(stack+8+8ull*i,8,0);
    PUT(stack+72,8,1);PUT(stack+80,8,bar);
    assert(!CALL("vkCmdPipelineBarrier",cmd,1,0x1000,0));
    PUT(color,4,0x3f800000);PUT(color+12,4,0x3f800000);
    PUT(stack+40,8,1);PUT(stack+48,8,bar+48);
    assert(!CALL("vkCmdClearColorImage",cmd,image,1,color));
    assert(!CALL("vkEndCommandBuffer",cmd,0,0,0));
    PUT(sub,4,4);PUT(sub+40,4,1);PUT(sub+48,8,WORD(cmd));
    assert(!CALL("vkQueueSubmit",queue,1,sub,0));
}
int main(void)
{
    static Machine state;
    Machine *m=&state;
    WImport imp={128,"vkCreateInstance",w_vulkan};
    WEntry code={0x140000100ull,callback};
    WProgram p={0};p.base=0x140000000ull;p.length=4096;p.imports=&imp;p.count=1;p.code=&code;p.ncode=1;
    u8 bytes[4096]={0};
    assert(w_load(m,&p,bytes,p.base));m->cpu.rsp-=256;
    m->present=frame;m->output=sound;
    assert(!CALL("SDL_LockMutex",0,0,0,0));
    assert(!CALL("SDL_UnlockMutex",0,0,0,0));
    u64 win=CALL("SDL_CreateWindow",0,32,24,0x10000000);
    assert(win && win<ARENA64);
    u64 a=w_alloc(m,256),out=w_alloc(m,256),event=w_alloc(m,128);
    assert(CALL("SDL_GetWindowSize",win,out,out+4,0) && GET(out,4)==32 && GET(out+4,4)==24);
    assert(!CALL("SDL_GetJoysticks",out,0,0,0) && GET(out,4)==0);
    w_event(m,26,1);
    assert(CALL("SDL_PollEvent",event,0,0,0) && GET(event,4)==0x300);
    assert(GET(event+24,4)==26 && GET(event+28,4)=='w' && GET(event+36,1));
    m->d.dx=2;
    assert(CALL("SDL_PollEvent",event,0,0,0) && GET(event+36,4)==0x40000000);
    u64 sem=CALL("SDL_CreateSemaphore",1,0,0,0);
    assert(CALL("SDL_TryWaitSemaphore",sem,0,0,0) && !CALL("SDL_TryWaitSemaphore",sem,0,0,0));
    u64 pcm=w_alloc(m,3200);PUT(pcm,4,0xedcc1234);
    PUT(a,4,0x8010);PUT(a+4,4,2);PUT(a+8,4,48000);
    u64 stream=CALL("SDL_OpenAudioDeviceStream",0xffffffff,a,code.pc,pcm);
    assert(stream && stream<ARENA64 && stream!=win);
    assert(CALL("SDL_ResumeAudioStreamDevice",stream,0,0,0));
    assert(!CALL("SDL_LoadObject",WORD("libcurl-x64.dll"),0,0,0));
    u64 module=CALL("SDL_LoadObject",WORD("vulkan-1.dll"),0,0,0);
    assert(module==VKLIB64 && CALL("SDL_Vulkan_LoadLibrary",0,0,0,0));
    u64 proc=CALL("SDL_Vulkan_GetVkGetInstanceProcAddr",0,0,0,0);
    assert(proc>=PROC64 && proc<PROC64+1280);
    assert(CALL("SDL_LoadFunction",module,WORD("vkGetInstanceProcAddr"),0,0)==proc);
    assert(w_call(m,proc,0,WORD("vkCreateInstance"),0,0)==IMPORT64);
    assert(!w_call(m,proc,0,WORD("vkNotAFunction"),0,0));
    u64 ext=CALL("SDL_Vulkan_GetInstanceExtensions",out,0,0,0);
    assert(GET(out,4)==2 && !strcmp(STR(GET(ext,8)),"VK_KHR_surface"));
    memset(M(a,256),0,256);PUT(a,4,1);PUT(a+48,4,2);PUT(a+56,8,ext);
    assert(!w_call(m,IMPORT64,a,0,out,0));
    u64 inst=GET(out,8);assert(inst && inst<ARENA64 && inst!=win);
    u64 create=w_call(m,proc,inst,WORD("vkCreateWin32SurfaceKHR"),0,0);
    assert(create && w_call(m,proc,inst,WORD("vkCreateDevice"),0,0));
    u64 ci=w_alloc(m,40);
    PUT(ci,4,1000009000);PUT(ci+32,8,stream);
    assert(w_call(m,create,inst,ci,0,out));
    PUT(m->cpu.rsp+40,8,0);PUT(m->cpu.rsp+48,8,0);
    PUT(m->cpu.rsp+56,8,32);PUT(m->cpu.rsp+64,8,24);PUT(m->cpu.rsp+72,8,0);
    m->cpu.rcx=m->cpu.rdx=m->cpu.r8=m->cpu.r9=0;
    u64 hwnd=w_windows(m,"CreateWindowExW");
    PUT(ci+32,8,hwnd);
    assert(hwnd && !w_call(m,create,inst,ci,0,out) && GET(out,8) && m->d.ww==32 && m->d.wh==24);
    assert(!CALL("vkDestroySurfaceKHR",inst,GET(out,8),0,0));
    m->cpu.rcx=hwnd;assert(w_windows(m,"DestroyWindow"));
    m->d.window=win;
    assert(!CALL("SDL_Vulkan_CreateSurface",stream,inst,0,out));
    assert(CALL("SDL_Vulkan_CreateSurface",win,inst,0,out));
    u64 surface=GET(out,8);assert(surface && surface<ARENA64 && surface!=inst);
    PUT(out,4,0);
    assert(!CALL("vkEnumeratePhysicalDevices",inst,out,0,0) && GET(out,4)>0);
    u64 physicals=w_alloc(m,8*GET(out,4));
    assert(!CALL("vkEnumeratePhysicalDevices",inst,out,physicals,0));
    u64 phys=GET(physicals,8);
    u64 support=w_call(m,proc,inst,WORD("vkGetPhysicalDeviceWin32PresentationSupportKHR"),0,0);
    assert(support && w_call(m,support,phys,0,0,0) && !w_call(m,support,0,0,0,0));
    u64 qinfo=w_alloc(m,40),priority=w_alloc(m,4);
    PUT(priority,4,0x3f800000);PUT(qinfo,4,2);PUT(qinfo+24,4,1);PUT(qinfo+32,8,priority);
    memset(M(a,256),0,256);PUT(a,4,3);PUT(a+20,4,1);PUT(a+24,8,qinfo);
    assert(!CALL("vkCreateDevice",phys,a,0,out));
    u64 dev=GET(out,8);
    assert(!CALL("vkGetDeviceQueue",dev,0,0,out));
    u64 queue=GET(out,8);
    mapped(m,phys,dev);
    u64 gdpa=w_call(m,proc,inst,WORD("vkGetDeviceProcAddr"),0,0);
    u64 present=w_call(m,gdpa,dev,WORD("vkQueuePresentKHR"),0,0);
    assert(present>=PROC64 && present<PROC64+1280);
    memset(M(a,256),0,256);PUT(a,4,1000001000);PUT(a+24,8,surface);
    PUT(a+32,4,2);PUT(a+36,4,44);PUT(a+44,4,32);PUT(a+48,4,24);
    assert(!CALL("vkCreateSwapchainKHR",dev,a,0,out));
    u64 swap=GET(out,8);
    PUT(out,4,2);
    assert(!CALL("vkGetSwapchainImagesKHR",dev,swap,out,out+8));
    u64 image=GET(out+8,8);
    PUT(m->cpu.rsp+40,8,0);PUT(m->cpu.rsp+48,8,out);
    assert(!CALL("vkAcquireNextImageKHR",dev,swap,BAD64,0) && !GET(out,4));
    memset(M(a,256),0,256);PUT(a,4,39);
    assert(!CALL("vkCreateCommandPool",dev,a,0,out));
    PUT(a,4,40);PUT(a+16,8,GET(out,8));PUT(a+28,4,1);
    assert(!CALL("vkAllocateCommandBuffers",dev,a,out,0));
    clear(m,GET(out,8),image,queue);
    u64 pi=w_alloc(m,64);
    PUT(pi,4,1000001001);PUT(pi+32,4,1);PUT(pi+40,8,WORD(swap));PUT(pi+48,8,w_alloc(m,4));
    u8 *saved=malloc(w_size(m));assert(saved);w_snapshot(m,saved,0);
    for(int j=0;j<2;j++){
        assert(!w_call(m,present,queue,pi,0,0));
        assert(m->posted && m->d.frames==1 && m->d.ms==16 && !m->cpu.trap);
        assert(w_call(m,present,queue,pi,0,0)!=0);
        memset(M(m->d.framebuffer,3072),0,3072);
        w_snapshot(m,saved,1);assert(!m->d.frames && !m->cpu.trap);
    }
    assert(shown==2 && heard==2);
    free(saved);w_destroy(m);return 0;
}'''


@pytest.mark.parametrize('compiler',gate.COMPILERS)
def test_swapchain(tmp_path,compiler):
    src = tmp_path/'guest.c'
    src.write_text(C)
    packs = ['core','sdl3','vulkan','net','codecs']
    runtime = [s for s in build.pack_sources(packs) if s.name!='desktop.c']
    args = ['/D_CRT_SECURE_NO_WARNINGS','/DW64_PORT','/DWIN32_LEAN_AND_MEAN','/MT',
            *(f'/I{d}' for d in build.INCLUDES),*runtime,*build.KERNELS,src]
    ver='14.44' if compiler=='clang-cl' else compiler
    tool=gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler=='clang-cl' else next(
        (gate.VS/'Tools/MSVC').glob(ver+'*/bin/Hostx64/x64/cl.exe'))
    cmd=(f'set "PATH={gate.INSTALLER};%PATH%" && call "{gate.VS}/Auxiliary/Build/vcvars64.bat" -vcvars_ver={ver} >nul && '
         f'"{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 /fp:strict /O1 @fixture.rsp /Fe:fixture.exe /link shell32.lib')
    for icd in [False,True] if os.environ.get('W64_TEST_SDK') else [False]:
        if icd:
            import vk_codegen
            sdk=Path(os.environ['W64_TEST_SDK'])
            xml=sdk/'share/vulkan/registry/vk.xml'
            vk_codegen.generate(xml if xml.exists() else sdk/'registry/vk.xml',tmp_path)
            args.extend(['/DW64_ICD',f'/I{sdk}/include',f'/I{tmp_path}'])
            cmd+=f' "{sdk}/Lib/vulkan-1.lib"'
        (tmp_path/'fixture.rsp').write_text('\n'.join(f'"{x}"' for x in args))
        subprocess.run(cmd,shell=True,check=True,cwd=tmp_path)
        subprocess.run([tmp_path/'fixture.exe'],cwd=tmp_path,check=True,timeout=30)
