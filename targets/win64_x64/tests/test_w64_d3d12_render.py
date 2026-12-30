"""Run translated guest commands through the real D3D12 software adapter."""
from pathlib import Path
import hashlib
import os
import subprocess
import sys

import pytest

TARGET = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TARGET), str(TARGET/'port/tools'), str(TARGET/'tests')]
import validate as gate
import w64_build as build
from gen_win64_x64 import generate
from test_w64_d3d12_guest import GUEST

HOST = r'''
#include <assert.h>
#include "bridge.h"
#include <d3dcompiler.h>
GfxState g_gfx;
int g_work_on;
u64 g_work_now[WC_N];
static int locked,posts;
void gfx_lock(void){assert(!locked);locked=1;}
void gfx_unlock(void){assert(locked);locked=0;}
static void submit(Machine *m,void *texture)
{
    assert(!locked && texture && texture==renderer(m)->shared);
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Texture2D_GetDesc((ID3D11Texture2D *)texture,&desc);
    assert(desc.Width==32 && desc.Height==24 && desc.Format==DXGI_FORMAT_R8G8B8A8_UNORM);
    posts++;
}
static const char *src[]={
    ("cbuffer Layer:register(b1){uint layer;};"
    "struct Vertex{float4 pos:SV_Position;float2 uv:TEXCOORD;};"
    "Vertex main(float4 p:POSITION){Vertex v;v.pos=float4(p.xy,layer?0.75:0.25,1);v.uv=p.zw;return v;}"),
    ("Texture2D tex; SamplerState nearest; cbuffer TableData:register(b2){uint tag;};"
    "cbuffer Data:register(b0){uint enabled;}; cbuffer Layer:register(b1){uint layer;};"
    "float4 main(float4 p:SV_Position,float2 uv:TEXCOORD):SV_Target{"
    "return layer||!enabled||tag!=42?float4(1,0,1,1):tex.SampleLevel(nearest,uv,0);}"),
    ("StructuredBuffer<uint> seed; cbuffer Params:register(b0){uint start;uint bias;};"
    "RWStructuredBuffer<uint> values; [numthreads(1,1,1)]"
    "void main(uint3 id:SV_DispatchThreadID){values[id.x]=start+bias+seed[0]+id.x;}")
};
static u64 shaders(Machine *m)
{
    static const char *profiles[]={"vs_5_0","ps_5_0","cs_5_0"};
    u64 code=w_alloc(m,3*sizeof(D3D12_SHADER_BYTECODE));
    for(UINT i=0;i<3;i++){
        ID3DBlob *b=NULL,*errors=NULL;
        HRESULT hr=D3DCompile(src[i],strlen(src[i]),NULL,NULL,NULL,"main",profiles[i],0,0,&b,&errors);
        if(errors) fprintf(stderr,"%s\n",(const char *)ID3D10Blob_GetBufferPointer(errors));
        DROP(errors);assert(SUCCEEDED(hr));
        u64 n=ID3D10Blob_GetBufferSize(b);
        PUT(code+16*i,8,w_copy(m,ID3D10Blob_GetBufferPointer(b),n));
        PUT(code+16*i+8,8,n);
        DROP(b);
    }
    return code;
}
static void until(Machine *m,UINT frame)
{
    for(UINT i=0;i<200000 && m->cpu.rip && !m->cpu.trap && (!frame || m->d.frames<frame);i++)
        w_step(m);
    if(m->cpu.trap || (frame?m->d.frames!=frame:m->cpu.rip || m->cpu.rax)){
        fprintf(stderr,"frame %u PC %llx guest line %llu trap %d\n",
                m->d.frames,m->cpu.rip,m->cpu.rax,(int)m->cpu.trap);
        exit(1);
    }
}
static void check(Machine *m,int overwrite)
{
    const u32 colors[]={0xffff0000,0xff00ff00,0xff0000ff,0xffffffff};
    for(UINT y=0;y<24;y++) for(UINT x=0;x<32;x++){
        u32 expected=overwrite?0xffff00ff:colors[(y>=12)*2+(x>=16)];
        u32 actual=(u32)GET(m->d.framebuffer+4*(y*32+x),4);
        if(actual!=expected){
            fprintf(stderr,"pixel %u,%u: %08x expected %08x\n",x,y,actual,expected);
            exit(2);
        }
    }
}
int main(void)
{
    Machine machine,*m=&machine;
    u8 *image=malloc(program.length);
    FILE *f=fopen("image.bin","rb");
    assert(f && image && fread(image,1,program.length,f)==program.length);
    fclose(f);assert(w_load(m,&program,image,program.base));free(image);
    u64 debug=w_alloc(m,24);
    m->cpu.rcx=debug;m->cpu.rdx=debug+16;PUT(debug+16,8,1);
    assert(w_d3d12(m,"D3D12GetDebugInterface")==0x80004002u && !GET(debug+16,8) && !m->gpu);
    m->cpu.rdx=0;assert(w_d3d12(m,"D3D12GetDebugInterface")==0x80004003u);
    w_free(m,debug);
    assert(SUCCEEDED(D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_WARP,NULL,0,NULL,0,7,&g_gfx.dev,NULL,&g_gfx.ctx)));
    w_boot(m);m->cpu.rcx=shaders(m);m->post_gpu=submit;
    /* Rebuild the open list after both offscreen draws. This covers
       earlier copies, constants, heap bindings and temporary arrays. */
    for(UINT i=0;i<200000 && !m->cpu.trap && m->cpu.rip;i++){
        if(m->cpu.rip==DX12PROC+8*13) {
            Object *list=d12_find(m,m->cpu.rcx,LIST);
            if(list && list->list.draws==2) break;
        }
        w_step(m);
    }
    assert(m->cpu.rip==DX12PROC+8*13 && !m->cpu.trap);
    u32 openSize=w_size(m);
    u8 *open=malloc(openSize);
    assert(open && openSize);
    w_snapshot(m,open,0);assert(!m->cpu.trap);
    assert(w_restore(m,open,openSize));free(open);
    until(m,1);
    assert(posts==1 && !renderer(m)->stage && m->d.draws==3 && !GET(m->d.framebuffer,4));
    u32 len=w_size(m);
    u8 *snap=malloc(len);
    assert(len && snap);
    w_snapshot(m,snap,0);assert(!m->cpu.trap && renderer(m)->stage);
    check(m,0);
    checkpoint_upload(m,snap,len);
    uploads(m);
    assert(w_restore(m,snap,len));
    u8 expected[32*24*4];
    memcpy(expected,R(m->d.framebuffer,sizeof expected),sizeof expected);
    m->post_gpu=NULL;
    for(int j=0;j<3;j++){
        until(m,2);assert(m->d.draws==6);
        check(m,0);
        assert(!memcmp(expected,R(m->d.framebuffer,sizeof expected),sizeof expected));
        until(m,3);assert(m->d.draws==9);check(m,1);
        until(m,0);
        assert(m->d.width==16 && m->d.height==8);
        assert(w_restore(m,snap,len) && m->d.frames==1 && m->d.draws==3);
        assert(m->capture_gpu(m));check(m,0);
        assert(!memcmp(expected,R(m->d.framebuffer,sizeof expected),sizeof expected));
    }
    until(m,3);check(m,1);
    pacing(m,snap,len);
    free(snap);assert(!locked);
    ID3D11DeviceContext_Release(g_gfx.ctx);ID3D11Device_Release(g_gfx.dev);return 0;
}
'''


@pytest.fixture(scope="module")
def frame_reference():
    return []


@pytest.mark.parametrize('compiler', gate.COMPILERS)
def test_translated_d3d12(tmp_path, compiler, frame_reference):
    gen = tmp_path/'gen'
    host = HOST.replace("int main(void)", (TARGET/"tests/w64_upload.h").read_text()+"\nint main(void)")
    host = host.replace("int main(void)", (TARGET/"tests/w64_present.h").read_text()+"\nint main(void)")
    if image := os.getenv('W64_SHEX_IMAGE'):
        gen.mkdir()
        from shex import pair_programs
        count = pair_programs(Path(image), gen/'shex.bin')
        header = (TARGET/'tests/w64_shex.h').read_text()
        host = host.replace('int main(void)', header+'\nint main(void)').replace(
            'until(m,1);', f'until(m,1); shex(m,{count});')
    run_fixture(tmp_path, compiler, GUEST, host)
    data = (gen/'present.bin').read_bytes()
    print(compiler, 'D3D11 pixels and F6', len(data), hashlib.sha256(data).hexdigest())
    if not frame_reference:
        frame_reference.append(data)
    assert data == frame_reference[0]


def run_fixture(tmp_path, compiler, guest, host, prepare=None):
    vc = gate.VS/'Auxiliary/Build/vcvars64.bat'

    def run(command, version, cwd):
        cmd = f'set "PATH={gate.INSTALLER};%PATH%" && call "{vc}" -vcvars_ver={version} >nul && {command}'
        subprocess.run(cmd, cwd=cwd, shell=True, check=True, timeout=150)

    (tmp_path/'guest.c').write_text(guest)
    run('cl /nologo /TC /std:c11 /W4 /WX /GS- /O1 /Zl guest.c /link '
        'd3d12.lib dxgi.lib dxguid.lib kernel32.lib /nodefaultlib '
        '/entry:entry /subsystem:console /out:guest.bin', '14.44', tmp_path)
    gen = tmp_path/'gen'
    info = generate(tmp_path/'guest.bin', gen, arena_mib=4096 if prepare else 768)
    assert not info['hook_count'] and not info['refused'] and info['addons']=='off'
    groups, _ = build.plan(gen, tmp_path/'out/fixture.exe')
    assert set(groups)=={'base','core','w64','d3d12'}
    if prepare:
        prepare(gen)
    (gen/'test.c').write_text(host)
    args = ['/D_CRT_SECURE_NO_WARNINGS','/DW64_PORT','/DWIN32_LEAN_AND_MEAN','/DW64_D3D12','/MT',
            f'/I{build.RUNTIME}/d3d12',*(f'/I{p}' for p in build.INCLUDES),*groups['w64'],gen/'test.c',
            *(s for s in build.sources(gen) if s.name!='desktop.c')]
    (gen/'test.rsp').write_text('\n'.join(f'"{x}"' for x in args))
    tool = gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler=='clang-cl' else 'cl'
    run(f'"{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 /fp:strict /O1 @test.rsp '
        '/Fe:fixture.exe /link d3d11.lib d3d12.lib d3dcompiler.lib dxgi.lib shell32.lib',
        '14.44' if compiler=='clang-cl' else compiler, gen)
    subprocess.run([gen/'fixture.exe'], cwd=gen, check=True, timeout=150)
