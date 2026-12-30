"""Translated SDK ABI, callback and pending event replay without a game or audio device."""
from hashlib import sha256
import subprocess

import pytest

from test_w64_witcher import TARGET, build, gate, generate


HOST = r'''
#include "base.h"
#include "w64.h"
#include <assert.h>
#include <stdlib.h>

static u32 pad_down,blocks;
u32 host_pads_read(HostPad pad[HOST_PADS])
{
    pad[0].buttons=pad_down?HOST_PAD_A:0;
    return 1;
}
void host_pad_right_stick(u32 player,s8 *x,s8 *y){assert(!player);*x=0;*y=0;}
static void pcm(Machine *m,const s16 *p,u32 n)
{
    assert(m->d.rate==48000 && n==800);
    for(u32 i=0;i<n;i++){
        int bus=blocks==0 || i<2,stereo=blocks==0 || i==0,lfe=!blocks && !i;
        int ramp=blocks==0 && i<2?2-(int)i:0;
        assert(p[2*i]==4096*bus+1000*stereo+100*lfe-2048*ramp);
        assert(p[2*i+1]==2048*bus-1000*stereo+100*lfe-1024*ramp);
    }
    blocks++;
}
static void until(Machine *m,u64 target)
{
    for(u32 i=0;i<100000 && m->cpu.rip && m->cpu.rip!=target && !m->cpu.trap;i++) w_step(m);
    if(m->cpu.trap || m->cpu.rip!=target || (!target && m->cpu.rax)){
        fprintf(stderr,"guest PC %llx line %llu trap %u\n",m->cpu.rip,m->cpu.rax,(u32)m->cpu.trap);
        exit(2);
    }
}
int main(void)
{
    Machine machine,*m=&machine;
    u8 *image=malloc(program.length);
    FILE *f=fopen("image.bin","rb");
    assert(f && image && fread(image,1,program.length,f)==program.length);
    fclose(f);assert(w_load(m,&program,image,program.base));free(image);
    m->output=pcm;w_boot(m);
    u32 slot=0;
    while(slot<program.count && strcmp(program.imports[slot].name,"Sleep")) slot++;
    assert(slot<program.count);
    u64 pause=IMPORT64+8*slot;
    until(m,pause);
    m->mix_frame(m);
    w_step(m);until(m,pause);
    w_event(m,4,1);w_event(m,4,0);m->d.dx=7;m->d.buttons=1;pad_down=1;
    w_pump_input(m);
    u32 size=w_size(m),end=0;
    u8 *snapshot=malloc(size),*first=NULL;
    assert(size && snapshot);w_snapshot(m,snapshot,0);
    for(u32 pass=0;pass<2;pass++){
        m->mix_frame(m);
        w_step(m);until(m,0);
        assert(blocks==pass+2);
        u32 length=w_size(m);
        u8 *result=malloc(length);
        assert(length && result);w_snapshot(m,result,0);assert(!m->cpu.trap);
        if(!pass){
            first=result;end=length;
            assert(w_restore(m,snapshot,size));
        }else{
            assert(end==length && !memcmp(first,result,length));
            FILE *out=fopen("replayed.bin","wb");
            assert(out && fwrite(result,1,end,out)==end && !fclose(out));
            free(result);
        }
    }
    free(first);free(snapshot);w_destroy(m);return 0;
}
'''


def run(command, version, cwd):
    vc = gate.VS/'Auxiliary/Build/vcvars64.bat'
    cmd = f'set "PATH={gate.INSTALLER};%PATH%" && call "{vc}" -vcvars_ver={version} >nul && {command}'
    subprocess.run(cmd, cwd=cwd, shell=True, check=True, timeout=150)


@pytest.fixture(scope='module')
def guest_image(tmp_path_factory):
    # Identical guest bytes (including PE timestamps) on all host compilers.
    tmp_path = tmp_path_factory.mktemp('wwise_image')
    (tmp_path/'xa.def').write_text('LIBRARY XAudio2_9Redist.dll\nEXPORTS\nXAudio2Create @1 NONAME\n')
    (tmp_path/'ds.def').write_text('LIBRARY DSOUND.dll\nEXPORTS\nDirectSoundEnumerateA @2 NONAME\nLegacyProbe @11 NONAME\n')
    guest = TARGET/'tests/w64_wwise_guest.c'
    run('lib /nologo /machine:x64 /def:xa.def /out:xa.lib && '
        'lib /nologo /machine:x64 /def:ds.def /out:ds.lib && '
        f'cl /nologo /TC /std:c11 /W4 /WX /GS- /O1 /Zl "{guest}" /link '
        'xa.lib ds.lib dxguid.lib kernel32.lib advapi32.lib dinput8.lib '
        '/Brepro /nodefaultlib /entry:entry /subsystem:console /out:guest.bin',
        '14.44', tmp_path)
    return tmp_path/'guest.bin', set()


@pytest.mark.parametrize('compiler', gate.COMPILERS)
def test_wwise_replay(tmp_path, compiler, guest_image):
    image, hashes = guest_image
    gen = tmp_path/'gen'
    info = generate(image, gen)
    assert info['addons']=='off' and not (info['hook_count'] or info['refused'] or info['unresolved'])
    assert {s['name'] for s in info['imports'] if s['pack']=='xaudio2'} == {1, 2, 11}
    groups, _ = build.plan(gen, tmp_path/'out/fixture.exe')
    assert {'input','xaudio2','platform','winapi'} <= set(groups)
    (gen/'assets').mkdir()
    (gen/'assets/old').write_bytes(b'old')
    (gen/'assets/new').write_bytes(b'new')
    (gen/'test.c').write_text(HOST)
    args = ['/D_CRT_SECURE_NO_WARNINGS','/DW64_PORT','/DWIN32_LEAN_AND_MEAN','/MT',
            *(f'/I{p}' for p in build.INCLUDES),*groups['w64'],gen/'test.c',
            *(s for s in build.sources(gen) if s.name!='desktop.c')]
    (gen/'test.rsp').write_text('\n'.join(f'"{x}"' for x in args))
    tool = gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler=='clang-cl' else 'cl'
    run(f'"{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 /fp:strict /O1 @test.rsp '
        '/Fe:fixture.exe /link shell32.lib normaliz.lib ole32.lib',
        '14.44' if compiler=='clang-cl' else compiler, gen)
    subprocess.run([gen/'fixture.exe'], cwd=gen, check=True, timeout=35)
    hashes.add(sha256((gen/'replayed.bin').read_bytes()).hexdigest())
    assert len(hashes)==1
    assert (gen/'saves/slot').read_bytes()==b'new'
    assert (gen/'saves/previous').read_bytes()==b'old'
    assert not (gen/'saves/stage').exists() and not (gen/'escape').exists()
    assert (gen/'assets/new').read_bytes()==b'new'
