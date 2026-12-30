"""No guest game PE or visible window. Only compile our synthetic C and a synthetic PE slice."""
from pathlib import Path
import sys
import subprocess
from struct import pack_into
import pytest
import zlib

TARGET = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TARGET),str(TARGET/'port/tools'),str(TARGET/'tests')]
from test_pe64 import fixture, OPT, BASE
from gen_win64_x64 import generate
from imports64 import resolve
import w64_build as build
import validate as gate


def test_packs():
    assert resolve('SDL2.dll','SDL_RenderPresent')=='sdl2'
    assert resolve('KERNEL32.dll','Sleep')=='core'
    with pytest.raises(ValueError):
        resolve('SDL2.dll','Sleep')


def test_address_taken_leaf(tmp_path):
    buf=fixture()
    for i in (0,1,10,13):
        pack_into('<II',buf,OPT+112+8*i,0,0)
    # The entry takes the address of an aligned leaf with no .pdata,
    # relocation or call. The leaf in turn takes another callback address.
    buf[0x1000:0x1008]=bytes.fromhex('488d05 f9050000 c3')
    buf[0x1600:0x1608]=bytes.fromhex('488d15 f9000000 c3')
    buf[0x1700]=0xc3
    image=tmp_path/'leaf.bin'
    image.write_bytes(buf)
    info=generate(image,tmp_path/'gen')
    assert info['modules'][0]['lea_extra']==2
    entries=''.join(p.read_text() for p in (tmp_path/'gen').glob('entry_*.inc'))
    assert all(hex(BASE+rva)+'ull' in entries for rva in (0x1600,0x1700))


def sample(path):
    buf=fixture()
    for i in (0,1,10,13):
        pack_into('<II',buf,OPT+112+8*i,0,0)
    # mov rax,gs:[58] / mov rax,[rax] / mov rax,[rax] / ret
    code=bytes.fromhex('65488b042558000000 488b00 488b00 c3')
    buf[0x1000:0x1000+len(code)]=code
    # compare candidate stack pointer to TEB.NtTib.StackLimit
    probe=bytes.fromhex('65483b0c2510000000 0f93c0 0fb6c0 c3')
    buf[0x1100:0x1100+len(probe)]=probe
    # PCM callback writes stereo to RDX. Discovered via TLS metadata.
    # Thread TLS notifications share this root. Only write to a real PCM buffer.
    buf[0x1200:0x120d]=bytes.fromhex('4883fa03 7606 c702 3412cced c3')
    path.write_bytes(buf)


HARNESS=r'''
#define COBJMACROS
#include <d3d11.h>
#include <assert.h>
#include "w64.h"
static u32 hash,pcm;
static u64 check_abi(Machine *m,const char *name)
{
    assert(IS("abi") && A(0)==1 && A(1)==2 && A(2)==3 && A(3)==4 && A(4)==5 && A(5)==6);
    assert(w_double(m,0)==0.25 && w_double(m,3)==-2.5);
    return 0x123456789abcdef0ull;
}
static void placed(Machine *m)
{
    MEMORY_BASIC_INFORMATION info;
    assert((u64)(uintptr_t)m->image==m->base && (u64)(uintptr_t)m->ram==ARENA64 && !m->host);
    assert(VirtualQuery(m->image+0x1000,&info,sizeof info) && info.Protect==PAGE_READONLY);
    assert(VirtualQuery(m->ram+(m->committed-ARENA64),&info,sizeof info) && info.State==MEM_RESERVE);
}
static void warp(Machine *m)
{
    ID3D11Device *dev=NULL;
    ID3D11DeviceContext *ctx=NULL;
    ID3D11Texture2D *tex=NULL,*readback=NULL;
    D3D11_TEXTURE2D_DESC desc={0};
    HRESULT hr=D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_WARP,NULL,0,NULL,0,D3D11_SDK_VERSION,&dev,NULL,&ctx);
    assert(SUCCEEDED(hr));
    desc.Width=320;desc.Height=200;desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
    desc.Format=DXGI_FORMAT_B8G8R8X8_UNORM;
    D3D11_SUBRESOURCE_DATA sub={R(GET(m->d.screen+32,8),256000),1280,0};
    assert(SUCCEEDED(ID3D11Device_CreateTexture2D(dev,&desc,&sub,&tex)));
    desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    assert(SUCCEEDED(ID3D11Device_CreateTexture2D(dev,&desc,NULL,&readback)));
    ID3D11DeviceContext_CopyResource(ctx,(ID3D11Resource *)readback,(ID3D11Resource *)tex);
    D3D11_MAPPED_SUBRESOURCE mapped={0};
    assert(SUCCEEDED(ID3D11DeviceContext_Map(ctx,(ID3D11Resource *)readback,0,D3D11_MAP_READ,0,&mapped)));
    hash=2166136261u;
    for(u32 y=0;y<200;y++){
        const u32 *row=(const u32 *)((const u8 *)mapped.pData+y*mapped.RowPitch);
        for(u32 x=0;x<320;x++) hash=(hash^(row[x]&0xffffff))*16777619u;
    }
    ID3D11DeviceContext_Unmap(ctx,(ID3D11Resource *)readback,0);
    ID3D11Texture2D_Release(readback);ID3D11Texture2D_Release(tex);
    ID3D11DeviceContext_Release(ctx);ID3D11Device_Release(dev);
}
static void samples(Machine *m,const s16 *v,u32 n)
{
    (void)m;assert(n==1260 && v[0]==0x1234 && v[1]==-0x1234);memcpy(&pcm,v,4);
}
static u64 invoke(Machine *m,const char *name,u64 a,u64 b,u64 c,u64 d,u64 e)
{
    m->cpu.rcx=a;m->cpu.rdx=b;m->cpu.r8=c;m->cpu.r9=d;PUT(m->cpu.rsp+40,8,e);
    return w_sdl2(m,name);
}
int main(void)
{
    static Machine state;
    Machine *m=&state;
    WProgram p=program;
    const WImport iat={0x2160,"abi",check_abi};
    p.imports=&iat;p.count=1;
    u8 buf[0x3000];
    FILE *f=fopen("image.bin","rb");assert(f && fread(buf,1,sizeof buf,f)==sizeof buf);fclose(f);
    u64 base=p.base+0x10000;
    assert(w_load(m,&p,buf,base));
    assert(GET(base+0x2080,8)==base+0x1100);
    placed(m);
    assert(m->image_access && m->image_access[0]==1 && GET(base,2)==0x5a4d);
    u8 dirty[2]={0};
    m->dirty_pages=dirty;
    for(u32 bytes=1;bytes<=8;bytes*=2){
        PUT(ARENA64+64,bytes,0xfedcba9876543210ull);
        assert(GET(ARENA64+64,bytes)==(0xfedcba9876543210ull&xb_lmask(bytes*8)));
    }
    assert(dirty[0] && !dirty[1]);dirty[0]=0;
    PUT(ARENA64+4095,8,0x12345678);
    assert(GET(ARENA64+4095,8)==0x12345678 && dirty[0] && dirty[1]);
    m->dirty_pages=NULL;
    m->cpu.zmm[31].q[7]=42;m->cpu.k[7]=123;
    assert(w_call(m,base+0x1000,0,0,0,0)==base+0x1100);
    assert(w_call(m,base+0x1100,ARENA64-1,0,0,0)==0);
    assert(w_call(m,base+0x1100,STACK64-4096,0,0,0)==1);
    m->cpu.rsp-=56;
    double x=0.25,y=-2.5;
    memcpy(&m->cpu.ymm[0],&x,8);memcpy(&m->cpu.ymm[3],&y,8);
    m->cpu.rcx=1;m->cpu.rdx=2;m->cpu.r8=3;m->cpu.r9=4;
    PUT(m->cpu.rsp,8,123);PUT(m->cpu.rsp+40,8,5);PUT(m->cpu.rsp+48,8,6);
    m->cpu.rip=GET(base+0x2160,8);w_step(m);
    assert(m->cpu.rax==0x123456789abcdef0ull && m->cpu.rip==123);
    m->cpu.rsp=STACK64-128;
    m->present=warp;m->output=samples;
    u64 job=w_spawn(m,base+0x1100,BAD64);
    assert(job && !GET(job,4));w_schedule(m,8);assert(GET(job,4) && GET(job+8,4)==1);
    assert(m->cpu.zmm[31].q[7]==42 && m->cpu.k[7]==123);
    w_args(m,L"G:\\game.exe -test");
    assert(m->d.argc==2);
    u64 utf8=invoke(m,"SDL_iconv_string",w_copy(m,"UTF-8",6),w_copy(m,"UTF-16LE",9),GET(m->d.wargv+8,8),12,0);
    assert(!strcmp(STR(utf8),"-test"));
    PUT(m->cpu.rsp+48,8,0x16362004u);
    u64 format=invoke(m,"SDL_CreateRGBSurfaceWithFormatFrom",0,320,200,0,0);
    assert(format && GET(GET(format+8,8)+17,1)==4 && GET(format+32,8)==0);
    invoke(m,"SDL_FreeSurface",format,0,0,0,0);
    u64 path=w_copy(m,L"G:\\screen.png",sizeof L"G:\\screen.png");
    m->cpu.rcx=path;m->cpu.rdx=w_copy(m,L"wb",6);
    u64 file=w_core(m,"_wfopen");assert(file);
    u64 png=invoke(m,"png_create_write_struct",0,0,0,0,0);
    invoke(m,"png_init_io",png,file,0,0,0);
    PUT(m->cpu.rsp+48,8,2);
    invoke(m,"png_set_IHDR",png,0,1,1,8);
    invoke(m,"png_write_info",png,0,0,0,0);
    invoke(m,"png_write_row",png,w_copy(m,"rgb",3),0,0,0);
    invoke(m,"png_write_end",png,0,0,0,0);
    m->cpu.rcx=file;assert(!w_core(m,"fclose"));
    invoke(m,"SDL_CreateWindow",0,0,0,640,480);
    u64 s=invoke(m,"SDL_CreateRGBSurface",0,2,1,8,0);
    u64 palette=GET(GET(s+8,8)+8,8);
    const u32 colors[]={0xff030201,0xffabcdef};
    invoke(m,"SDL_SetPaletteColors",palette,w_copy(m,colors,8),0,2,0);
    PUT(GET(s+32,8)+1,1,1);
    u64 t=invoke(m,"SDL_CreateTexture",1,0,0,2,1);
    assert(!invoke(m,"SDL_UpperBlit",s,0,t,0,0));
    assert(!invoke(m,"SDL_RenderCopy",1,t,0,0,0));
    assert(!invoke(m,"Mix_OpenAudioDevice",44100,0x8010,2,0,0));
    invoke(m,"Mix_HookMusic",base+0x1200,0,0,0,0);
    u32 snap_size=w_size(m);
    u8 *snap=malloc(snap_size);assert(snap);w_snapshot(m,snap,0);
    for(int j=0;j<2;j++){
        hash=pcm=0;
        invoke(m,"SDL_RenderPresent",1,0,0,0,0);
        assert(hash==EXPECTED && pcm==0xedcc1234 && m->d.frames==1 && m->d.ms==28);
        printf("%08x %08x\n",hash,pcm);
        memset(M(GET(m->d.screen+32,8),256000),0,256000);
        m->d.callback=0;m->cpu.rcx=99;
        m->cpu.zmm[31].q[7]=0;m->cpu.k[7]=0;
        assert(w_restore(m,snap,snap_size));
        placed(m);
        assert(m->cpu.zmm[31].q[7]==42 && m->cpu.k[7]==123);
        assert(m->d.frames==0 && m->cpu.rcx==base+0x1200);
    }
    free(snap);w_destroy(m);return 0;
}'''


def compiled(gen,compiler,*defines):
    packs=('core','sdl2','net','gdi','winmm')
    runtime=[p for p in build.pack_sources(packs) if p.name!='desktop.c']
    args=['/D_CRT_SECURE_NO_WARNINGS','/DW64_PORT','/DWIN32_LEAN_AND_MEAN','/MT',*defines,
          *(f'/I{d}' for d in build.INCLUDES),*runtime,*build.KERNELS,*gen.glob('*.c')]
    # Keep the command under cmd.exe's limit even in a long worktree.
    (gen/'fixture.rsp').write_text('\n'.join(f'"{x}"' for x in args))
    ver='14.44' if compiler=='clang-cl' else compiler
    tool=gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler=='clang-cl' else next(
        (gate.VS/'Tools/MSVC').glob(ver+'*/bin/Hostx64/x64/cl.exe'))
    cmd=(f'set "PATH={gate.INSTALLER};%PATH%" && call "{gate.VS}/Auxiliary/Build/vcvars64.bat" -vcvars_ver={ver} >nul && '
         f'"{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 /fp:strict /O1 @fixture.rsp /Fe:fixture.exe /link /HIGHENTROPYVA:NO d3d11.lib shell32.lib')
    subprocess.run(cmd,shell=True,check=True,cwd=gen)


@pytest.mark.parametrize('compiler',gate.COMPILERS)
def test_warp_rewind(tmp_path,compiler):
    image=tmp_path/'synthetic.bin'
    sample(image)
    gen=tmp_path/'gen'
    info=generate(image,gen)
    assert not info['hook_count'] and not info['refused']
    assert all(len((gen/u).read_text().splitlines())<=400 for u in info['units'])
    expected=2166136261
    for _ in range(200):
        for v in [0x010203]*160+[0xefcdab]*160:
            expected=((expected^v)*16777619)&0xffffffff
    harness=gen/'fixture.c'
    harness.write_text(HARNESS.replace('EXPECTED',f'{expected}u'))
    compiled(gen,compiler,'/DW64_IDENTITY')
    run=subprocess.run([gen/'fixture.exe'],cwd=gen,check=True,capture_output=True,text=True,timeout=30)
    png=(gen/'saves/screen.png').read_bytes()
    assert png[:8]==bytes.fromhex('89504e470d0a1a0a')
    pos=8
    encoded=b''
    while pos<len(png):
        n=int.from_bytes(png[pos:pos+4],'big')
        chunk=png[pos+4:pos+8+n]
        assert zlib.crc32(chunk)==int.from_bytes(png[pos+8+n:pos+12+n],'big')
        if chunk.startswith(b'IDAT'):
            encoded+=chunk[4:]
        pos+=12+n
    assert zlib.decompress(encoded)==bytes([0])+b'rgb'
    assert expected==0x23f6b9c5
    assert run.stdout.splitlines()==[f'{expected:08x} edcc1234']*2


CHAIN=r'''
#include <assert.h>
#include "w64.h"
static Machine one,many;
static u64 seed=88172645463325252ull;
static u32 next(u32 n){seed^=seed<<13;seed^=seed>>7;seed^=seed<<17;return (u32)(seed%n);}
int main(void)
{
    static u8 buf[0x3000];
    FILE *f=fopen("image.bin","rb");
    assert(f && fread(buf,1,sizeof buf,f)==sizeof buf);fclose(f);
    Machine *all[]={&one,&many};
    for(int j=0;j<2;j++){
        assert(w_load(all[j],&program,buf,program.base));
        w_boot(all[j]);
        for(int k=0;k<4;k++) all[j]->cpu.ymm[k].d[0]=0x3f800000u+(u32)k;
    }
    u32 total=0,most=0;
    while(many.cpu.rip){
        u32 grant=1+next(60);
        many.posted=!next(9);
        u32 used=w_advance(&many,grant);
        assert(used && used<=grant && (used==1 || !many.posted) && !many.left);
        total+=used;if(used>most) most=used;
        for(u32 j=0;j<used;j++) assert(one.cpu.rip && w_advance(&one,1)==1);
        assert(!memcmp(&one.cpu,&many.cpu,offsetof(X64Cpu,context)));
        for(u64 p=0;p<HEAP64-ARENA64;p+=4096){
            assert(one.permissions[p>>12]==many.permissions[p>>12]);
            if(one.permissions[p>>12]!=PAGE_STACK_RESERVE64)
                assert(!memcmp(one.ram+p,many.ram+p,4096));
        }
    }
    assert(!one.cpu.rip && one.cpu.rsi && one.cpu.rdi==200);
    u64 rax=w_call(&many,program.base+0x1100,9,0,0,0);
    assert(rax==w_call(&one,program.base+0x1100,9,0,0,0));
    printf("%u %u\n",total,most);
    w_destroy(&one);w_destroy(&many);return 0;
}'''


@pytest.mark.parametrize('compiler',gate.COMPILERS)
def test_chained_parts(tmp_path,compiler):
    """Tail calls between parts spend exactly the dispatches they replace."""
    buf=fixture()
    for i in (0,1,3,9,10,13):
        pack_into('<II',buf,OPT+112+8*i,0,0)
    code={0x1000:'bb28000000 89d9 e8f4000000 4801c6 e8ec010000 4c8d15e5020000 41ffd2 ffcb 75e3 c3',
          0x1100:'51 85c9 7409 ffc9 d1e9 e8f2ffffff 59 8d444801 c3',
          0x1200:'488d1408 c3', 0x1300:'4883c705 660ffec1 f30f58d3 c3'}
    for at,text in code.items():
        raw=bytes.fromhex(text)
        buf[at:at+len(raw)]=raw
    image=tmp_path/'chain.bin'
    image.write_bytes(buf)
    gen=tmp_path/'gen'
    info=generate(image,gen)
    assert 'to=T_140001100;' in (gen/info['units'][0]).read_text()
    (gen/'fixture.c').write_text(CHAIN)
    compiled(gen,compiler)
    run=subprocess.run([gen/'fixture.exe'],cwd=gen,capture_output=True,text=True,timeout=30)
    assert not run.returncode, run.stderr
    total,most=map(int,run.stdout.split())
    assert total>300
    assert (most>20)==(compiler=='clang-cl')
