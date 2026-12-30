"""Execute translated Win64 D3D11 guest code against a windowless WARP device."""
from pathlib import Path
import os
import struct
import subprocess
import sys

import pytest

TARGET=Path(__file__).resolve().parents[1]
sys.path[:0]=[str(TARGET),str(TARGET/'port/tools')]
import validate as gate
import w64_build as build
from gen_win64_x64 import generate

C=r'''
#include <assert.h>
#include "present.h"
#include "w64.h"
#include "bridge.h"
GfxState g_gfx;
int g_work_on;
u64 g_work_now[WC_N];
static int locked,posts,locks;
void gfx_lock(void){assert(!locked);locked=1;locks++;}
void gfx_unlock(void){assert(locked);locked=0;}
static void submit(Machine *m,void *texture)
{
    assert(texture && !locked && m->d.width==32 && m->d.height==24);
    assert(texture==gpu(m)->frame);
    posts++;
}
static void until(Machine *m,UINT frame)
{
    for(UINT i=0;i<200000 && m->cpu.rip && !m->cpu.trap && (!frame || m->d.frames<frame);i++)
        w_step(m);
    if(m->cpu.trap || (frame?m->d.frames!=frame:m->cpu.rip || m->cpu.rax)){
        fprintf(stderr,"frame %u PC %llx guest result %llu trap %d\n",
                m->d.frames,m->cpu.rip,m->cpu.rax,(int)m->cpu.trap);
        exit(1);
    }
}
/* Independent WARP resample of every live resource. Also checks that
   a second invalidation uses the existing per-resource staging objects. */
static void resample(Machine *m,u8 *expected,u8 *copy,u32 length)
{
    State *s=dx_state(m);
    u32 allocations=0;
    for(int pass=0;pass<2;pass++){
        u32 before=gpu(m)->readbacks;
        for(UINT i=0;i<s->high;i++){
            Obj *o=object(m,s->objects[i]);
            if(o && resource(o->kind)) dx_dirty(m,o->va);
        }
        assert(w_checkpoint(m,copy,0) && !memcmp(expected,copy,length));
        assert(gpu(m)->readbacks>before);
        if(pass) assert(allocations==gpu(m)->staging_allocations);
        allocations=gpu(m)->staging_allocations;
    }
}
static void check(Machine *m)
{
    const u32 colors[]={0xffff0000,0xff00ff00,0xff0000ff,0xffffffff};
    for(UINT y=0;y<24;y++) for(UINT x=0;x<32;x++){
        u32 expected=colors[(y>=12)*2+(x>=16)];
        if(x<8) expected&=0xff7f7f7f;
        u32 actual=(u32)GET(m->d.framebuffer+4*(y*32+x),4);
        if(actual!=expected){
            fprintf(stderr,"pixel %u,%u: %08x expected %08x\n",x,y,actual,expected);
            exit(2);
        }
    }
}
static u64 bind_call(Machine *m,UINT k,u64 a,u64 b,u64 c)
{
    m->cpu.rip=TOKEN+8*k;m->cpu.rcx=dx_state(m)->single[CTX];
    m->cpu.rdx=a;m->cpu.r8=b;m->cpu.r9=c;
    return w_d3d11(m,"@dispatch");
}
static void check_bindings(Machine *m)
{
    Pipeline *p=&dx_state(m)->pipe;
    Stage *ps=&p->stage[2];
    u64 args=w_alloc(m,32);
    PUT(args,8,ps->cb[0]);PUT(args+8,8,ps->sampler[0]);PUT(args+16,8,ps->shader);
    assert(ps->cb[0] && ps->sampler[0] && ps->shader);
    assert(!bind_call(m,16,0,1,args) && !bind_call(m,10,0,1,args+8));
    int before=locks;
    assert(!bind_call(m,16,0,1,args) && !bind_call(m,10,0,1,args+8));
    assert(!bind_call(m,9,ps->shader,0,0) && !bind_call(m,43,p->raster,0,0));
    assert(!bind_call(m,24,p->topology,0,0) && !bind_call(m,17,p->layout,0,0));
    assert(!bind_call(m,35,p->blend,0,p->mask) && locks==before);
    assert(bind_call(m,9,ps->shader,0,1)==INVALID);
    assert(bind_call(m,10,0,2,args+8)==INVALID);
    before=locks;
    assert(!bind_call(m,10,0,1,args+8) && locks==before+1);
    assert(!bind_call(m,35,p->blend,0,42) && p->mask==42 && locks==before+2);
    assert(!bind_call(m,110,0,0,0));
    assert(p->mask==UINT_MAX);
    assert(!gpu(m)->cb_valid[2] && !gpu(m)->sampler_valid[2]);
}
int main(void)
{
    Machine machine,*m=&machine;
    u8 *image=malloc(program.length);
    FILE *f=fopen("image.bin","rb");
    assert(f && image && fread(image,1,program.length,f)==program.length);
    fclose(f);assert(w_load(m,&program,image,program.base));free(image);
    assert(SUCCEEDED(D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_WARP,NULL,0,NULL,0,7,&DEV,NULL,&DC)));
    w_boot(m);m->post_gpu=submit;
    m->d.ms=2;
    until(m,1);assert(m->d.ms==17);
    assert(posts==1 && !gpu(m)->stage && m->d.draws==4 && !GET(m->d.framebuffer,4));
    u32 len=w_size(m);
    u8 *snap=malloc(len);
    assert(len && snap);
    w_snapshot(m,snap,0);assert(!m->cpu.trap && gpu(m)->stage);
    check(m);
    u32 reads=gpu(m)->readbacks,allocs=gpu(m)->staging_allocations;
    assert(reads && allocs && allocs<dx_state(m)->high);
    u8 *repeat=malloc(len);
    assert(repeat && w_checkpoint(m,repeat,0) && !memcmp(snap,repeat,len));
    assert(w_checkpoint(m,repeat,1) && !memcmp(snap,repeat,len));
    assert(gpu(m)->readbacks==reads && gpu(m)->staging_allocations==allocs);
    printf("WARP first %u maps, %u resource stages, unchanged 0 maps\n",reads,allocs);
    resample(m,snap,repeat,len);
    free(repeat);
    u8 expected[32*24*4];
    memcpy(expected,R(m->d.framebuffer,sizeof expected),sizeof expected);
    m->post_gpu=NULL;
    for(int j=0;j<2;j++){
        m->d.ms+=3;
        until(m,2);assert(m->d.draws==8 && m->d.ms==34);
        check(m);
        assert(!memcmp(expected,R(m->d.framebuffer,sizeof expected),sizeof expected));
        u32 n=w_size(m);
        u8 *after=malloc(n),*again=malloc(n);
        assert(after && again && w_checkpoint(m,after,0));
        assert(w_restore(m,after,n) && w_checkpoint(m,again,0));
        assert(!memcmp(after,again,n));
        resample(m,after,again,n);
        free(after);free(again);
        m->d.ms+=1;
        until(m,3);assert(m->d.ms==50);
        assert(GET(m->d.framebuffer,4)==0xffff00ff && m->d.draws==8);
        until(m,0);
        assert(m->d.width==16 && m->d.height==8);
        assert(w_restore(m,snap,len) && m->d.frames==1 && m->d.draws==4);
        assert(m->capture_gpu(m));check(m);
    }
    check_bindings(m);
    free(snap);w_destroy(m);assert(!locked);
    ID3D11DeviceContext_Release(DC);ID3D11Device_Release(DEV);return 0;
}
'''


def shader_inputs(root):
    """Read bare or embedded containers and optional HLSL alongside them."""
    for path in sorted(root.rglob('*')):
        if not path.is_file():
            continue
        data=path.read_bytes()
        off=data.find(b'DXBC')
        if off<0 and path.suffix.lower() in ('.vsh','.psh'):
            yield (1 if path.suffix.lower()=='.vsh' else 2),data
        while off>=0:
            n,parts=struct.unpack_from('<II',data,off+24)
            assert 32+parts*4<=n<=len(data)-off and parts, path
            yield 0,data[off:off+n]
            off=data.find(b'DXBC',off+n)


@pytest.mark.parametrize('compiler',gate.COMPILERS)
def test_translated_d3d11(tmp_path,compiler):
    run_guest(tmp_path,compiler,False)


@pytest.mark.parametrize('compiler',gate.COMPILERS)
def test_factorio_preflight(tmp_path,compiler):
    run_guest(tmp_path,compiler,True)


def run_guest(tmp_path,compiler,preflight):
    vc=gate.VS/'Auxiliary/Build/vcvars64.bat'
    def run(command,version,cwd):
        cmd=f'set "PATH={gate.INSTALLER};%PATH%" && call "{vc}" -vcvars_ver={version} >nul && {command}'
        subprocess.run(cmd,cwd=cwd,shell=True,check=True,timeout=120)
    guest=TARGET/'tests/w64_dx11_guest.c'
    option='/DPREFLIGHT' if preflight else ''
    run(f'cl {option} /nologo /TC /std:c11 /W4 /WX /GS- /O1 /Zl "{guest}" /link '
        'd3d11.lib dxgi.lib dxguid.lib d3dcompiler.lib kernel32.lib ole32.lib shell32.lib user32.lib bcrypt.lib advapi32.lib /nodefaultlib '
        '/entry:entry /subsystem:console /out:guest.bin','14.44',tmp_path)
    gen=tmp_path/'gen'
    info=generate(tmp_path/'guest.bin',gen)
    assert not info['hook_count'] and not info['refused']
    groups,_=build.plan(gen,tmp_path/'out/fixture.exe')
    extra={'platform','ui','audio','gdi','winapi'} if preflight else set()
    assert set(groups)=={'base','core','w64','d3d11'} | extra
    fixture=C
    if preflight:
        assets=gen/'assets/User'
        assets.mkdir(parents=True)
        (assets/'probe.dat').write_bytes(b'packaged')
        (assets/'sibling.dat').write_bytes(b'second')
        fixture=fixture.replace('int main(void)',r'''
static unsigned heard;
static s16 samples[128];
static void receive(Machine *m,const s16 *pcm,u32 frames)
{
    assert(frames==64 && m->d.rate==48000 && heard<2);
    if(heard) assert(!memcmp(samples,pcm,sizeof samples));
    else memcpy(samples,pcm,sizeof samples);
    assert(pcm[1] || pcm[2]);heard++;
}
int main(void)''').replace('w_boot(m);',r'''
    w_args(m,L"G:\\bin\\x64\\demo.exe");
    m->audio_service=w_audio;m->output=receive;
    w_event(m,4,1);m->d.dx=7;
    w_boot(m);''').replace('free(snap);','assert(heard==2);free(snap);')
    if root:=os.getenv('W64_SHADER_DIR'):
        inputs=list(shader_inputs(Path(root)))
        assert inputs
        with (gen/'shaders.bin').open('wb') as out:
            for kind,data in [*inputs,(0,b'')]:
                out.write(struct.pack('<II',kind,len(data))+data)
        header=(TARGET/'tests/w64_shader_corpus.h').read_text()
        fixture=fixture.replace('int main(void)',header+'\nint main(void)').replace(
            'until(m,1);','until(m,1); shader_corpus(m);')
    (gen/'test.c').write_text(fixture)
    args=['/D_CRT_SECURE_NO_WARNINGS','/DW64_PORT','/DWIN32_LEAN_AND_MEAN','/DW64_D3D11','/MT',
          f'/I{build.RUNTIME}/d3d11',*(f'/I{p}' for p in build.INCLUDES),*groups['w64'],gen/'test.c',
          *(s for s in build.sources(gen) if s.name!='desktop.c')]
    (gen/'test.rsp').write_text('\n'.join(f'"{x}"' for x in args))
    tool=gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler=='clang-cl' else 'cl'
    run(f'"{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 /fp:strict /O1 @test.rsp '
        '/Fe:fixture.exe /link d3d11.lib shell32.lib ole32.lib normaliz.lib','14.44' if compiler=='clang-cl' else compiler,gen)
    subprocess.run([gen/'fixture.exe'],cwd=gen,check=True,timeout=30)
    if preflight:
        assert (assets/'probe.dat').read_bytes()==b'packaged'
        assert (gen/'saves/User/probe.dat').read_bytes()==struct.pack('<I',76543)
