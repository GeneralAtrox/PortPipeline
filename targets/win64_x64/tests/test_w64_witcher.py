"""No game files required. Exercise delay and ordinary slots, COM and F6."""
import json
from pathlib import Path
from struct import pack_into
import subprocess
import sys
import pytest

TARGET = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TARGET),str(TARGET/'port/tools'),str(TARGET/'tests')]
from test_pe64 import fixture, OPT
from gen_win64_x64 import generate, service_name
from modules64 import forward, dependencies, layout
from imports64 import resolve, uses_dx12
import validate as gate
import w64_build as build


def dll(path, target=None):
    buf=fixture()
    for i in (1,13):
        pack_into('<II',buf,OPT+112+i*8,0,0)
    if target:
        pack_into('<I',buf,0x2330,0x2350)
        pack_into('48s',buf,0x2350,target.encode())
    path.write_bytes(buf)


def app(tmp_path):
    path=tmp_path/'app.exe'
    buf=fixture()
    pack_into('<II',buf,OPT+112,0,0)
    pack_into('<Q',buf,0x2148,(1<<63)+5)
    path.write_bytes(buf)
    return path


def test_forward_chain(tmp_path):
    path=app(tmp_path)
    x,y,z=(tmp_path/f'{n}.dll' for n in 'xyz')
    dll(x,'Y.#5')
    dll(y,'z.dll.abc')
    dll(z)
    paths=dependencies([path],tmp_path)
    assert paths==[path,x,y,z]
    mods,order,slots=layout(paths,False)
    assert order==['z.dll','y.dll','x.dll','app.exe']
    assert len(slots)==4 and all(s['pack']=='guest' and s['target']==mods['z.dll'].offset+0x1300
                                 for s in slots)
    generate(path,tmp_path/'gen',guest_dir=tmp_path)
    build.plan(tmp_path/'gen',tmp_path/'out/test.exe')
    dll(z,'x.abc')
    with pytest.raises(ValueError,match='cyclic'):
        layout(paths,False)
    dll(z,'KERNELBASE.Unknown')
    with pytest.raises(ValueError,match='unresolved import'):
        layout(paths,False)
    assert all(s['pack']=='unresolved' for s in layout(paths,True)[2])


@pytest.mark.parametrize('bad',['x.#-1','x.#65536','a/b.f','abc.','..x.abc','a.#'])
def test_bad_forward(bad):
    with pytest.raises(ValueError):
        forward(bad)


def test_normaliz(tmp_path):
    path=app(tmp_path)
    dll(tmp_path/'x.dll','kernelbase.IdnToAscii')
    gen=tmp_path/'gen'
    info=generate(path,gen,guest_dir=tmp_path)
    assert len(info['imports'])==4
    assert all((s['dll'],s['name'],s['pack'])==('kernelbase.dll','IdnToAscii','platform')
               and s['forwarded_from'][0][0]=='x.dll' for s in info['imports'])
    assert 'platform' in build.groups(gen)
    assert [s.get('delay',False) for s in info['imports']]==[False,False,True,True]
    assert '2147483651' in (gen/'module_0.inc').read_text()


S5=[('sl.interposer','D3D12CreateDevice'),('dxgi','CreateDXGIFactory1'),
    ('sl.interposer','slInit'),('dinput8','DirectInput8Create'),('hid','HidP_GetCaps'),
    ('xinput9_1_0','XInputGetState'),('xaudio2_9redist',1),('dsound',11),
    ('winhttp','WinHttpOpen'),('kernelbase','IdnToAscii')]
PACKS={'vendor','d3d12','input','offline','platform','xaudio2'}


def plan(tmp_path,imports):
    dx=uses_dx12(imports)
    slots=[dict(dll=d,name=n,pack=resolve(d,n,dx12=dx)) for d,n in imports]
    info=dict(imports=slots,hook_count=0,addons='off',refused=0,units=[])
    (tmp_path/'port.json').write_text(json.dumps(info))
    return build.groups(tmp_path)


def test_sdk_device_ordinal(tmp_path):
    imports = [('D3D12.DLL', 101), ('dxgi', 'CreateDXGIFactory1')]
    assert set(plan(tmp_path, imports)) == {'base', 'core', 'w64', 'd3d12'}
    assert service_name(dict(dll='D3D12.DLL', name=101)) == 'D3D12CreateDevice'
    assert service_name(dict(dll='dsound.dll', name=11)) == 'dsound#11'
    debug = ('d3d12', 102)
    assert not uses_dx12([debug])
    assert resolve(*debug) == 'd3d12'
    assert service_name(dict(dll='d3d12', name=102)) == 'D3D12GetDebugInterface'
    for dll, symbol in [('d3d12', 110), ('sl.interposer', 101), ('dxgi', 101), ('d3d12', '101')]:
        assert not uses_dx12([(dll, symbol)])
        with pytest.raises(ValueError):
            resolve(dll, symbol)


def test_manifest_isolation(tmp_path):
    for imports in [[('sdl2','SDL_RenderPresent')],[('vulkan-1','vkCreateInstance')],
                    [('gdi32','SwapBuffers')],[('dxgi','CreateDXGIFactory1'),('xinput1_4','XInputGetState')]]:
        assert not PACKS.intersection(plan(tmp_path,imports))
    assert set(plan(tmp_path,S5))==PACKS|{'core','base','w64'}
    with pytest.raises(ValueError):
        resolve('xaudio2_9redist',2)
    with pytest.raises(ValueError):
        resolve('sl.interposer','slUnexpected')


@pytest.mark.parametrize('compiler',gate.COMPILERS)
def test_warp_replay(tmp_path,compiler):
    plan(tmp_path,S5)
    sources=[s for s in build.sources(tmp_path) if s.name!='desktop.c']
    args=['/D_CRT_SECURE_NO_WARNINGS','/DW64_PORT','/DWIN32_LEAN_AND_MEAN','/MT',
          *(f'/I{p}' for p in build.INCLUDES),*build.KERNELS,*sources,
          Path(__file__).with_name('w64_dx12.c')]
    (tmp_path/'test.rsp').write_text('\n'.join(f'"{x}"' for x in args))
    tool=gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler=='clang-cl' else 'cl'
    ver='14.44' if compiler=='clang-cl' else compiler
    vc=gate.VS/'Auxiliary/Build/vcvars64.bat'
    cmd=(f'set "PATH={gate.INSTALLER};%PATH%" && call "{vc}" -vcvars_ver={ver} >nul && '
         f'"{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 /fp:strict /O1 @test.rsp '
         '/Fe:fixture.exe /link d3d11.lib d3d12.lib dxgi.lib dxguid.lib shell32.lib normaliz.lib ole32.lib')
    subprocess.run(cmd,cwd=tmp_path,shell=True,check=True,timeout=150)
    initial=None
    for args in ([],['--mt-live','off'],['--mt-live','on']):
        subprocess.run([tmp_path/'fixture.exe',*args],cwd=tmp_path,check=True,timeout=35)
        if args:
            point=(tmp_path/'mixed.bin').read_bytes()
            assert point and (initial is None or point==initial)
            initial=point
