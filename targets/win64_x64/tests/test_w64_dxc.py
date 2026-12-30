"""SDK guest calls translated to C. Only the synthetic host harness runs."""
from hashlib import sha256
from pathlib import Path
import os
import subprocess

import pytest

from test_w64_wwise import TARGET, build, gate, generate, run

HOST = r'''
#include "dxc_guest.h"
#include <assert.h>
GfxState g_gfx;
int g_work_on;
u64 g_work_now[WC_N];
void gfx_lock(void){}
void gfx_unlock(void){}

static void execute(Machine *m,int pause)
{
    for(UINT i=0;i<100000 && !m->cpu.trap && m->cpu.rip;i++){
        if(pause && m->cpu.rip==DXC_PROC+3*8 && A(6) && A(3)==9) return;
        w_step(m);
    }
    if(pause || m->cpu.rip || m->cpu.trap || m->cpu.rax){
        fprintf(stderr,"DXC pc %llx line %llu trap %d\n",m->cpu.rip,m->cpu.rax,(int)m->cpu.trap);
        exit(1);
    }
}
int main(int argc,char **argv)
{
    (void)argv;
    Machine machine,*m=&machine;
    FILE *f=fopen("image.bin","rb");
    u8 *image=malloc(program.length);
    assert(f && image && fread(image,1,program.length,f)==program.length);
    fclose(f);assert(w_load(m,&program,image,program.base));free(image);
    assert(SUCCEEDED(D3D11CreateDevice(NULL,D3D_DRIVER_TYPE_WARP,NULL,0,NULL,0,7,&g_gfx.dev,NULL,&g_gfx.ctx)));
    w_boot(m);m->cpu.rcx=argc>1;
    execute(m,1);
    u32 len=w_size(m),end=0;
    u8 *snap=malloc(len),*first=NULL;
    assert(snap && len);w_snapshot(m,snap,0);assert(!m->cpu.trap);
    DWORD handles=0;
    for(UINT pass=0;pass<2;pass++){
        execute(m,0);
        assert(!GetModuleHandleW(L"dxcompiler.dll"));
        u32 n=w_size(m);
        u8 *final=malloc(n);
        assert(n && final);w_snapshot(m,final,0);assert(!m->cpu.trap);
        DWORD count;
        assert(GetProcessHandleCount(GetCurrentProcess(),&count));
        if(!pass){
            end=n;first=final;handles=count;
            assert(w_restore(m,snap,len));
        }else{
            assert(n==end);
            for(u32 i=0;i<n;i++) if(first[i]!=final[i]){
                fprintf(stderr,"different byte %u: %u vs %u\n",i,first[i],final[i]);exit(2);
            }
            printf("replay %u bytes, handles %lu -> %lu\n",n,handles,count);
            FILE *out=fopen("replay.bin","wb");
            assert(out && fwrite(final,1,n,out)==n && !fclose(out));
            free(final);
        }
    }
    free(first);free(snap);w_destroy(m);DROP(g_gfx.ctx);DROP(g_gfx.dev);
    return 0;
}
'''


@pytest.fixture(scope='module')
def translated(tmp_path_factory):
    root = tmp_path_factory.mktemp('dxc')
    guest = TARGET/'tests/w64_dxc_guest.cpp'
    run(f'cl /nologo /TP /std:c++17 /W4 /WX /GS- /GR- /O1 /Zl "{guest}" /link '
        'dxcompiler.lib dxguid.lib d3d12.lib user32.lib kernel32.lib shell32.lib ole32.lib uuid.lib '
        '/Brepro /nodefaultlib /entry:entry /subsystem:console /out:guest.bin', '14.44', root)
    gen = root/'gen'
    info = generate(root/'guest.bin', gen)
    assert info['addons']=='off' and not (info['hook_count'] or info['refused'] or info['unresolved'])
    groups, _ = build.plan(gen, root/'out/fixture.exe')
    assert {'platform','winapi','ui','d3d12'} <= set(groups)
    (gen/'assets/assetdir').mkdir(parents=True)
    (gen/'assets/testdir').mkdir()
    (gen/'assets/main.hlsl').write_bytes(b'[numthreads(1,1,1)] void main(){}')
    (gen/'host.c').write_text(HOST)
    args = ['/D_CRT_SECURE_NO_WARNINGS','/DW64_PORT','/DWIN32_LEAN_AND_MEAN','/DW64_D3D12','/MT',
            f'/I{build.RUNTIME}/d3d12',*(f'/I{p}' for p in build.INCLUDES),*groups['w64'],gen/'host.c',
            *(s for s in build.sources(gen) if s.name!='desktop.c')]
    (gen/'test.rsp').write_text('\n'.join(f'"{x}"' for x in args))
    return gen, {False:set(), True:set()}


@pytest.mark.parametrize('compiler', gate.COMPILERS)
def test_dxc_replay(translated, compiler):
    gen, hashes = translated
    tool = gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler=='clang-cl' else 'cl'
    run(f'"{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 /fp:strict /O1 @test.rsp '
        '/Fe:fixture.exe /link d3d11.lib d3d12.lib dxgi.lib shell32.lib normaliz.lib ole32.lib',
        '14.44' if compiler=='clang-cl' else compiler, gen)
    kits = Path(os.environ['ProgramFiles(x86)'])/'Windows Kits/10/bin'
    present = any(kits.glob('10.*/x64/dxcompiler.dll')) or (Path(os.environ['SystemRoot'])/'System32/dxcompiler.dll').exists()
    for enabled in ([False, True] if present else [False]):
        env = os.environ.copy()
        env.pop('DXC_HOST_DLL', None)
        if not enabled:
            env['DXC_HOST_DLL'] = str(gen/'Steam/steamapps/common/game/dxcompiler.dll')
        command = [gen/'fixture.exe']+(['sdk'] if enabled else [])
        subprocess.run(command, cwd=gen, env=env, check=True, timeout=60)
        digest = sha256((gen/'replay.bin').read_bytes()).hexdigest()
        print(compiler, 'sdk', enabled, digest)
        hashes[enabled].add(digest)
        assert len(hashes[enabled])==1
