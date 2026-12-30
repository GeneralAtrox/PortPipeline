"""Wave 3 contract identity, source isolation and guest-state replay."""
import hashlib
import json
from pathlib import Path
import subprocess

import pytest
from test_w64_port import build, gate
from test_w64_crucible import test_generated_iat as check_iat
from devices64 import ORDINALS, UNITS
from imports64 import entry, resolve


@pytest.mark.parametrize('pair,name', ORDINALS.items())
def test_device_ordinal(tmp_path, pair, name):
    dll, ordinal = pair
    check_iat(tmp_path, dll, ordinal, name)
    with pytest.raises(ValueError):
        resolve(dll, str(ordinal))
    with pytest.raises(ValueError):
        resolve(dll, 65535)


@pytest.mark.parametrize('table', ['imports', 'dynamic'])
def test_pack_edges(tmp_path, table):
    plan = dict(hook_count=0, addons='off', refused=0, imports=[], dynamic=[], units=[])
    def verify(slots, pack, units):
        plan[table] = slots
        (tmp_path/'port.json').write_text(json.dumps(plan))
        groups = build.groups(tmp_path)
        assert set(groups) == {'base', 'core', 'w64', pack}
        assert {src.stem for src in groups[pack] if src in build.OPTIONAL} == units
    verify([], 'core', set())
    for (dll, symbol), (pack, unit) in UNITS.items():
        slot = dict(dll=dll+'.dll', name=symbol, pack=pack)
        assert resolve(slot['dll'], symbol) == pack and entry(slot) == unit
        verify([slot], pack, {unit})
        if unit in ('interop', 'debug_layer', 'diagnostics'):
            assert [p.stem for p in build.groups(tmp_path)[pack]] == [unit]
    for dll, symbol, pack in [
        ('xinput1_3', 2, 'input'), ('xinput1_3', 3, 'input'), ('xaudio2_9', 1, 'xaudio2'),
        ('winmm', 'waveOutReset', 'audio'), ('libxell', 'xellGetSleepMode', 'vendor'),
        ('libxess_fg', 'xefgSwapChainGetProperties', 'vendor'), ('ws2_32', 23, 'net'),
        ('sdl2', 'SDL_GetVersion', 'sdl2'), ('sdl3', 'SDL_GetWindowSize', 'sdl3'),
        ('d3d11', 'D3D11CreateDevice', 'd3d11'), ('d3d12', 101, 'd3d12')]:
        verify([dict(dll=dll, name=symbol, pack=pack)], pack, set())
    assert resolve('xinput1_3', 'XInputGetState') == 'ui'  # existing late probe
    with pytest.raises(ValueError):
        resolve('sdl3', 'SDL_JoystickGetGUID')
    with pytest.raises(ValueError):
        verify([dict(dll='ws2_32', name=12, pack='core')], 'core', set())


@pytest.fixture(scope='module')
def reference():
    return []


@pytest.mark.parametrize('compiler', gate.COMPILERS)
def test_devices(tmp_path, compiler, reference):
    # Only the dependency gates are needed from the graphics backends.
    packs = {'core', 'input', 'audio', 'xaudio2', 'sdl2', 'net', 'vendor', 'diagnostics', 'winapi'}
    units = {unit for pack, unit in UNITS.values()}
    runtime = [p for p in build.pack_sources(packs)
               if p.name != 'desktop.c' and (p not in build.OPTIONAL or p.stem in units)]
    runtime.extend([build.RUNTIME/'d3d11/interop.c', build.RUNTIME/'d3d12/debug_layer.c'])
    groups = {pack: [] for pack in packs}
    for src in runtime:
        groups.setdefault(build.EXTENSIONS.get(src, src.parent.name), []).append(src)
    flags = build.extension_flags(groups)
    args = [*flags, '/D_CRT_SECURE_NO_WARNINGS', '/DW64_PORT', '/DWIN32_LEAN_AND_MEAN', '/MT',
            *(f'/I{folder}' for folder in build.INCLUDES), *runtime, *build.KERNELS,
            Path(__file__).with_name('w64_devices.c')]
    (tmp_path/'test.rsp').write_text('\n'.join(f'"{x}"' for x in args))
    version = '14.44' if compiler == 'clang-cl' else compiler
    tool = gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler == 'clang-cl' else 'cl'
    cmd = (f'set "PATH={gate.INSTALLER};%PATH%" && call "{gate.VS}/Auxiliary/Build/vcvars64.bat" '
           f'-vcvars_ver={version} >nul && "{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 '
           '/fp:strict /O1 @test.rsp /Fe:test.exe /link shell32.lib ole32.lib')
    subprocess.run(cmd, shell=True, cwd=tmp_path, check=True, timeout=150)
    subprocess.run([tmp_path/'test.exe'], cwd=tmp_path, check=True, timeout=30)
    checkpoint = tmp_path/'devices.bin'
    data = checkpoint.read_bytes()
    checkpoint.unlink()
    print(compiler, len(data), hashlib.sha256(data).hexdigest())
    if not reference:
        reference.append(data)
    assert data == reference[0]
