"""Exact import identity, extension isolation and serialized guest behavior."""
from collections import Counter
import json
import hashlib
from pathlib import Path
from struct import pack_into
import subprocess

import pytest

from test_w64_port import gate, build, generate, fixture, OPT
from gen_win64_x64 import service_name
from imports64 import entry, ORDINALS, resolve, UNITS


@pytest.mark.parametrize('dll,ordinal,name', [
    ('oleaut32', 4, 'SysAllocStringLen'), ('oleaut32', 411, 'SafeArrayCreateVector'),
    ('d3d12', 102, 'D3D12GetDebugInterface'),
    ('dsound', 9, 'GetDeviceID'),
    ('shell32', 165, 'SHCreateDirectory'),
    ('shlwapi', 219, 'QISearch'),
])
def test_generated_iat(tmp_path, dll, ordinal, name):
    source = fixture()
    pack_into('<II', source, OPT+112, 0, 0)
    pack_into('<16s', source, 0x2180, (dll+'.dll').encode())
    pack_into('<QQ', source, 0x2140, (1 << 63)+ordinal, 0)
    image = tmp_path/'wave.exe'
    image.write_bytes(source)
    gen = tmp_path/'gen'
    meta = generate(image, gen)
    assert [(s['name'], s.get('delay', False)) for s in meta['imports']] == [
        (ordinal, False), (ordinal, True)]
    assert not meta['unresolved'] and not meta['hook_count'] and not meta['refused']
    assert meta['addons'] == 'off'
    service = 'w_'+entry(meta['imports'][0])
    text = ''.join(p.read_text() for p in gen.glob('iat_*.inc'))
    assert text.count(f'"{name}",{service}') == 2


def test_contracts():
    assert len(UNITS) == 889
    with pytest.raises(ValueError):
        resolve('oleaut32', 11)
    with pytest.raises(ValueError):
        resolve('oleaut32', '4')
    with pytest.raises(ValueError):
        resolve('ole32', 4)
    assert Counter(unit for _, unit in UNITS.values()) == {
        'paths': 36, 'pipes': 5, 'registry': 16, 'pe_resources': 30, 'exception': 3,
        'display_config': 55, 'threads': 3, 'scheduling': 48, 'fibers': 5,
        'vcruntime': 28, 'automation': 22, 'identity': 48, 'providers': 23, 'process_info': 37,
        'calendar': 28, 'event_log': 16, 'drawing': 22, 'dialogs': 56, 'shell_items': 6, 'nt_file': 7,
        'peripherals': 33, 'joysticks': 27, 'address_ex': 25, 'winrt': 20, 'debug_info': 18,
        'socket_ex': 12, 'effects': 7, 'diagnostics': 3, 'spatial': 2, 'interop': 1, 'debug_layer': 1,
        'ucrt': 126, 'core': 99, 'winapi': 13, 'platform': 6, 'mapping': 2}
    for (dll, name), (pack, unit) in UNITS.items():
        slot = dict(dll=dll.upper()+'.DLL', name=name, pack=pack)
        assert resolve(slot['dll'], name) == pack and entry(slot) == unit
    for (dll, ordinal), name in ORDINALS.items():
        slot = dict(dll=dll+'.dll', name=ordinal, pack=resolve(dll, ordinal))
        assert service_name(slot) == name and slot['name'] == ordinal
        assert entry(slot) == entry(dict(slot, name=name))
    assert UNITS['vcruntime140', '__processing_throw'] == ('eh', 'vcruntime')
    assert resolve('kernel32', 'GetThreadGroupAffinity') == 'platform'
    assert resolve('kernel32', 'WaitForThreadpoolWorkCallbacks') == 'winapi'
    for family, names in [('math', ('log1pl', 'expm1l')), ('time', ('_timespec32_get', '_timespec64_get'))]:
        for symbol in names:
            assert resolve(f'api-ms-win-crt-{family}-l1-1-0', symbol) == 'ucrt'
    assert resolve('d3d12', 102) == 'd3d12'
    with pytest.raises(ValueError):
        resolve('d3d12', 110)
    with pytest.raises(ValueError):
        resolve('user32', 'CreateFiber')


@pytest.mark.parametrize('table', ['imports', 'dynamic'])
def test_selection(tmp_path, table):
    manifest = dict(hook_count=0, addons='off', refused=0, imports=[], dynamic=[], units=[])
    optional = {unit for pack, unit in UNITS.values() if pack != 'core' and (unit != pack or unit in build.FOLDERS)}
    for dll, name, expected in [
        ('advapi32', 'GetTokenInformation', {'identity'}), ('advapi32', 'EventRegister', {'event_log'}),
        ('kernel32', 'GetErrorMode', {'process_info'}), ('kernel32', 'GetCurrencyFormatEx', {'calendar'}),
        ('crypt32', 'CertOpenSystemStoreA', {'providers'}), ('oleaut32', 4, {'automation'}),
        ('user32', 'DialogBoxParamW', {'dialogs'}), ('gdi32', 'GetPixel', {'drawing'}),
        ('oleaut32', 2, set()), ('user32', 'GetDesktopWindow', set()), ('gdi32', 'GetDeviceCaps', set()),
        ('kernel32', 'Sleep', set()), ('kernel32', 'GetACP', set()),
        ('kernel32', 'CreateNamedPipeW', {'pipes'}),
        ('kernel32', 'MoveFileW', {'paths'}), ('kernel32', 'SetDllDirectoryW', {'pe_resources'}),
        ('kernel32', 'CreateFiber', {'fibers'}), ('kernel32', 'QueueUserAPC', {'scheduling'}),
        ('vcruntime140_1', '__CxxFrameHandler4', {'vcruntime'}),
        ('user32', 'MonitorFromRect', {'display_config'}), ('d3d12', 102, set())]:
        pack = resolve(dll, name)
        manifest[table] = [dict(dll=dll, name=name, pack=pack)]
        (tmp_path/'port.json').write_text(json.dumps(manifest))
        assert {src.stem for src in build.sources(tmp_path)} & optional == expected
        assert set(build.groups(tmp_path)) == {'base', 'core', 'w64', pack}


@pytest.fixture(scope="module")
def checkpoint_bytes():
    return []


@pytest.mark.parametrize('compiler', gate.COMPILERS)
def test_guest_services(tmp_path, compiler, checkpoint_bytes):
    packs = {'core', 'winapi', 'platform', 'eh', 'ui', 'gdi'}
    runtime = [src for src in build.pack_sources(packs) if src.name != 'desktop.c']
    sources = [*runtime, *build.KERNELS, Path(__file__).with_name('w64_crucible.c')]
    flags = build.extension_flags({pack: build.pack_sources({pack}) for pack in packs})
    assert len(flags) == 9 and '/DW64_IDENTITY' not in flags
    args = [*flags, '/D_CRT_SECURE_NO_WARNINGS', '/DW64_PORT', '/DWIN32_LEAN_AND_MEAN', '/DW64_FH4', '/DW64_PIPES',
            '/MT', *(f'/I{folder}' for folder in build.INCLUDES), *sources]
    (tmp_path/'test.rsp').write_text('\n'.join(f'"{x}"' for x in args))
    version = '14.44' if compiler == 'clang-cl' else compiler
    tool = gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler == 'clang-cl' else 'cl'
    cmd = (f'set "PATH={gate.INSTALLER};%PATH%" && call "{gate.VS}/Auxiliary/Build/vcvars64.bat" '
           f'-vcvars_ver={version} >nul && "{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 '
           '/fp:strict /O1 @test.rsp /Fe:test.exe /link shell32.lib normaliz.lib ole32.lib')
    subprocess.run(cmd, shell=True, cwd=tmp_path, check=True, timeout=150)
    (tmp_path/'data').mkdir()
    subprocess.run([tmp_path/'test.exe'], cwd=tmp_path, check=True, timeout=30)
    assert (tmp_path/'data/saves/wave/b.sav').read_bytes() == b'wave'
    assert not (tmp_path/'data/saves/wave/a.sav').exists()
    assert not (tmp_path/'saves').exists()
    snapshot = tmp_path/'checkpoint.bin'
    data = snapshot.read_bytes()
    print(compiler, len(data), hashlib.sha256(data).hexdigest())
    if not checkpoint_bytes:
        checkpoint_bytes.append(data)
    assert data == checkpoint_bytes[0]
    snapshot.unlink()
