"""Windowless translated startup. Real SHEX is optional outside the local audit."""
import os
from pathlib import Path
import struct
import subprocess

import pytest

from test_w64_witcher import TARGET, build, gate, generate
from shex import pair_programs

EXPORTS = {'CreateDXGIFactory', 'CreateDXGIFactory1', 'CreateDXGIFactory2',
           'D3D12CreateDevice', 'D3D12SerializeRootSignature', 'D3D12SerializeVersionedRootSignature'}

HOST = r'''
#include "bridge.h"
#include "base.h"
#include <d3dcompiler.h>
#include <assert.h>
GfxState g_gfx;
int g_work_on;
u64 g_work_now[WC_N];
void gfx_lock(void){}
void gfx_unlock(void){}
u32 host_pads_read(HostPad pad[HOST_PADS])
{
    pad[0].buttons=HOST_PAD_A;pad[0].x=32;return 1;
}
void host_pad_right_stick(u32 player,s8 *x,s8 *y){assert(!player);*x=0;*y=0;}
static int blocks;
static void pcm(Machine *m,const s16 *p,u32 n)
{
    assert(n==64 && m->d.rate==48000);
    for(int i=0;i<64;i++) assert(p[2*i]==100+i && p[2*i+1]==-100-i);
    blocks++;
}
static void synthetic(void)
{
    const char *src[]={"float4 main(uint i:SV_VertexID):SV_Position{return float4(i,0,0,1);}",
                       "float4 main():SV_Target{return float4(1,0,0,1);}"};
    ID3DBlob *blob[2]={0};
    UINT header[4]={0};
    for(int i=0;i<2;i++){
        assert(SUCCEEDED(D3DCompile(src[i],strlen(src[i]),NULL,NULL,NULL,"main",
            i?"ps_5_0":"vs_5_0",0,0,&blob[i],NULL)));
        header[i+1]=(UINT)ID3D10Blob_GetBufferSize(blob[i]);
    }
    FILE *f=fopen("assets/test.bundle","wb");
    assert(f && fwrite(header,4,4,f)==4);
    for(int i=0;i<2;i++){
        assert(fwrite(ID3D10Blob_GetBufferPointer(blob[i]),1,header[i+1],f)==header[i+1]);
        DROP(blob[i]);
    }
    fclose(f);
}
static void run(Machine *m,u64 target)
{
    for(u32 i=0;i<100000 && m->cpu.rip!=target && m->cpu.rip && !m->cpu.trap;i++) w_step(m);
    if(m->cpu.trap || m->cpu.rip!=target || (!target && m->cpu.rax)){
        fprintf(stderr,"RED guest PC %llx line %llu trap %u\n",m->cpu.rip,m->cpu.rax,(u32)m->cpu.trap);
        exit(2);
    }
}
int main(int argc,char **argv)
{
    (void)argv;
    if(argc==1) synthetic();
    Machine machine,*m=&machine;
    FILE *f=fopen("image.bin","rb");
    u8 *image=malloc(program.length);
    assert(f && image && fread(image,1,program.length,f)==program.length);
    fclose(f);assert(w_load(m,&program,image,program.base));free(image);
    assert(m->capacity==CAP64);
    assert(SUCCEEDED(D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_WARP,NULL,0,NULL,0,7,&g_gfx.dev,NULL,&g_gfx.ctx)));
    w_boot(m);m->output=pcm;
    w_event(m,4,1);m->d.dx=7;m->d.buttons=1;
    UINT slot=0;
    while(slot<program.count && strcmp(program.imports[slot].name,"GetQueuedCompletionStatus")) ++slot;
    assert(slot<program.count);
    run(m,IMPORT64+8*slot);
    u32 n=w_size(m),end=0;
    assert(n && n<(32u<<20) && m->d.brk-ARENA64>(3ull<<30));
    u8 *snapshot=malloc(n),*reference=NULL;
    assert(snapshot);w_snapshot(m,snapshot,0);assert(!m->cpu.trap);
    for(int pass=1;pass<=2;pass++){
        run(m,0);
        assert(blocks==pass*2 && m->d.rumble[0]==0x22000c);
        u32 len=w_size(m);
        u8 *result=malloc(len);
        assert(len && result);w_snapshot(m,result,0);assert(!m->cpu.trap);
        if(pass==1){
            end=len;reference=result;
            /* The saved read handle must still resolve to the original layer. */
            FILE *shadow=fopen("saves/test.bundle","wb");
            assert(shadow && fwrite("later",1,5,shadow)==5);
            fclose(shadow);
            assert(w_restore(m,snapshot,n) && !m->d.rumble[0]);
        }else{
            assert(end==len && !memcmp(reference,result,len));
            free(result);
        }
    }
    free(reference);free(snapshot);w_destroy(m);
    ID3D11DeviceContext_Release(g_gfx.ctx);ID3D11Device_Release(g_gfx.dev);
    return 0;
}
'''


@pytest.mark.parametrize('compiler', gate.COMPILERS)
def test_red_startup(tmp_path, compiler):
    def run(command, version, cwd):
        vc = gate.VS/'Auxiliary/Build/vcvars64.bat'
        cmd = f'set "PATH={gate.INSTALLER};%PATH%" && call "{vc}" -vcvars_ver={version} >nul && {command}'
        subprocess.run(cmd, cwd=cwd, shell=True, check=True, timeout=150)

    (tmp_path/'sl.def').write_text('LIBRARY sl.interposer.dll\nEXPORTS\n'+'\n'.join(sorted(EXPORTS))+'\n')
    guest = TARGET/'tests/w64_red_guest.c'
    run('lib /nologo /machine:x64 /def:sl.def /out:sl.lib && '
        f'cl /nologo /TC /std:c11 /W4 /WX /GS- /O1 /Zl "{guest}" /link '
        'sl.lib dxguid.lib kernel32.lib shell32.lib ole32.lib uuid.lib winhttp.lib wininet.lib '
        'winmm.lib dinput8.lib xinput.lib /nodefaultlib /entry:entry /subsystem:console /out:guest.bin',
        '14.44', tmp_path)
    gen = tmp_path/'gen'
    info = generate(tmp_path/'guest.bin', gen, arena_mib=4096)
    assert info['addons']=='off' and not (info['hook_count'] or info['refused'] or info['unresolved'])
    assert {s['name'] for s in info['imports']
            if s['dll'].lower()=='sl.interposer.dll' and s['pack']=='d3d12'} == EXPORTS
    groups, _ = build.plan(gen, tmp_path/'out/fixture.exe')
    assert {'input','audio','offline','d3d12'} <= set(groups) and 'd3d11' not in groups
    (gen/'assets').mkdir()
    # CREATE_ALWAYS reports whether the backing file already existed. Disk
    # persists across F6, so both runs must start from an existing save.
    save = gen/'saves/User/Documents/The Witcher 3/settings'
    save.parent.mkdir(parents=True)
    save.write_bytes(b'previous settings')
    real = os.getenv('W64_SHEX_IMAGE')
    if real:
        pairs = gen/'pairs.bin'
        assert pair_programs(Path(real), pairs)==205
        data = pairs.read_bytes()
        vs, ps, inputs = struct.unpack_from('<III', data)
        (gen/'assets/test.bundle').write_bytes(b'RED3'+data[:12+vs+ps+inputs*24])
        pairs.unlink()
    (gen/'test.c').write_text(HOST)
    args = ['/D_CRT_SECURE_NO_WARNINGS','/DW64_PORT','/DWIN32_LEAN_AND_MEAN','/DW64_D3D12','/MT',
            f'/I{build.RUNTIME}/d3d12',*(f'/I{p}' for p in build.INCLUDES),*groups['w64'],gen/'test.c',
            *(s for s in build.sources(gen) if s.name!='desktop.c')]
    (gen/'test.rsp').write_text('\n'.join(f'"{x}"' for x in args))
    tool = gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler=='clang-cl' else 'cl'
    run(f'"{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 /fp:strict /O1 @test.rsp '
        '/Fe:fixture.exe /link d3d11.lib d3d12.lib d3dcompiler.lib dxgi.lib shell32.lib normaliz.lib ole32.lib',
        '14.44' if compiler=='clang-cl' else compiler, gen)
    subprocess.run([gen/'fixture.exe']+(['shex'] if real else []), cwd=gen, check=True, timeout=35)
    assert save.read_bytes()==bytes(4)+b'DXBC'
