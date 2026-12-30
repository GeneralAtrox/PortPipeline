"""Wave 5 exact imports, isolated links and checkpoint equivalence."""
from collections import Counter
import hashlib
import json
from pathlib import Path
from struct import pack_into
import subprocess

import pytest
from test_w64_port import build, fixture, gate, generate, OPT
from gen_win64_x64 import service_name
from imports64 import resolve, entry
from optin64 import PACKS


def slot(dll, name):
    return dict(dll=dll.upper()+'.DLL', name=name, pack=resolve(dll, name, dx12=True))


def manifest(tmp_path, slots, dynamic=False):
    info = dict(imports=[], dynamic=[], units=[], refused=0, addons='off', hook_count=0)
    if any(s['pack'] == 'directml' for s in slots):
        info['imports'].append(slot('d3d12', 101))
    info['dynamic' if dynamic else 'imports'].extend(slots)
    (tmp_path/'port.json').write_text(json.dumps(info))
    return build.plan(tmp_path, tmp_path/'empty.exe')[0]


def test_exact_identities():
    assert Counter(PACKS.values()) == dict(diagnostics=39, steam_offline=18, playfab_offline=21,
                                           presence_offline=11, media_foundation=30, video_io=35, directml=1)
    for (dll, name), pack in PACKS.items():
        assert resolve(dll.upper()+'.DLL', name, dx12=True) == pack
        assert entry(slot(dll, name)) == ('profiling' if pack == 'diagnostics' else pack)
        for bad_dll, bad_name in [(dll, str(name)+'!'), ('unknown', name)]:
            with pytest.raises(ValueError):
                resolve(bad_dll, bad_name, dx12=True)
    for name in ['1', '#1', 2, 'DMLCreateDevice']:
        with pytest.raises(ValueError):
            resolve('DirectML', name, dx12=True)
    with pytest.raises(ValueError):
        resolve('directml.dll', 1)


@pytest.mark.parametrize('dynamic', [False, True])
def test_sources(tmp_path, dynamic):
    for pack in [None, *sorted(set(PACKS.values()))]:
        slots = [slot(*pair) for pair, owner in PACKS.items() if owner == pack][:1]
        groups = manifest(tmp_path, slots, dynamic)
        sources = {p.parent.name for members in groups.values() for p in members}
        selected = sources.intersection(PACKS.values())
        assert selected == ({pack} if pack else set())
        assert '/DW64_OFFLINE_SDK' not in build.extension_flags(groups)
        assert ('/DW64_MF' in build.extension_flags(groups)) == (pack == 'media_foundation')
        assert ('/DW64_SDK' in build.extension_flags(groups)) == bool(pack)
        rsp = (tmp_path/'link.rsp').read_text()
        for name in set(PACKS.values()):
            assert ('obj_'+name in rsp) == (name == pack)
    groups = manifest(tmp_path, [slot('d3d9', 'D3DPERF_EndEvent')], dynamic)
    assert [p.name for p in groups['diagnostics']] == ['diagnostics.c']
    assert '/DW64_SDK' not in build.extension_flags(groups)
    groups = manifest(tmp_path, [slot('d3d9', 'D3DPERF_EndEvent'),
                                 slot('tracyclient', '___tracy_emit_zone_end')], dynamic)
    assert {p.name for p in groups['diagnostics']} == {'profiling.c', 'diagnostics.c'}
    assert {'/DW64_DIAGNOSTICS', '/DW64_SDK'} <= set(build.extension_flags(groups))
    with pytest.raises(ValueError):
        manifest(tmp_path, [dict(dll='mf', name='MFStartup', pack='media_foundation')])


@pytest.mark.parametrize('pack', sorted(set(PACKS.values())))
def test_guest_iat(tmp_path, pack):
    dll, name = next(key for key, value in PACKS.items() if value == pack)
    source = fixture()
    pack_into('<II', source, OPT+112, 0, 0)
    pack_into('<40s', source, 0x2180, (dll+'.dll').encode())
    if isinstance(name, int):
        pack_into('<QQ', source, 0x2140, (1 << 63)+name, 0)
        # DX12 device on the normal table, DirectML ordinal on delay only.
        pack_into('<5I', source, 0x2100, 0x2500, 0, 0, 0x2520, 0x2160)
        pack_into('<QQ', source, 0x2500, (1 << 63)+101, 0)
        pack_into('<16s', source, 0x2520, b'd3d12.dll')
    else:
        pack_into('<QQ', source, 0x2140, 0x2600, 0)
        pack_into('<H256s', source, 0x2600, 0, name.encode())
    image = tmp_path/'guest.exe'
    image.write_bytes(source)
    gen = tmp_path/'gen'
    info = generate(image, gen)
    assert not (info['unresolved'] or info['refused'] or info['hook_count'])
    slots = [s for s in info['imports'] if s['pack'] == pack]
    assert [s.get('delay', False) for s in slots] == ([True] if pack == 'directml' else [False, True])
    text = ''.join(p.read_text() for p in gen.glob('iat_*.inc'))
    assert text.count(f'"{service_name(slots[0])}",w_{entry(slots[0])}') == len(slots)
    assert pack in build.groups(gen)


@pytest.fixture(scope='module')
def checkpoint():
    return []


@pytest.mark.parametrize('compiler', gate.COMPILERS)
def test_guest_optin(tmp_path, compiler, checkpoint):
    run_checkpoint(tmp_path, compiler, checkpoint, PACKS, 'w64_optin.c')


def run_checkpoint(tmp_path, compiler, checkpoint, packs, fixture_name):
    groups = manifest(tmp_path, [slot(*pair) for pair in packs])
    # Deliberately omit the DX12 backend to exercise the unbacked device path.
    runtime = [p for k in ['core', *sorted(set(packs.values()))] for p in groups[k] if p.name != 'desktop.c']
    args = [*build.extension_flags(groups), '/D_CRT_SECURE_NO_WARNINGS', '/DW64_PORT',
            '/DWIN32_LEAN_AND_MEAN', '/MT', *(f'/I{p}' for p in build.INCLUDES),
            *runtime, *build.KERNELS, Path(__file__).with_name(fixture_name)]
    (tmp_path/'test.rsp').write_text('\n'.join(f'"{a}"' for a in args))
    version = '14.44' if compiler == 'clang-cl' else compiler
    tool = gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler == 'clang-cl' else 'cl'
    cmd = (f'set "PATH={gate.INSTALLER};%PATH%" && call "{gate.VS}/Auxiliary/Build/vcvars64.bat" '
           f'-vcvars_ver={version} >nul && "{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 '
           '/fp:strict /O1 @test.rsp /Fe:test.exe /link shell32.lib ole32.lib')
    subprocess.run(cmd, shell=True, cwd=tmp_path, check=True, timeout=150)
    subprocess.run([tmp_path/'test.exe'], cwd=tmp_path, check=True, timeout=30)
    path = tmp_path/'checkpoint.bin'
    data = path.read_bytes()
    path.unlink()
    print(compiler, len(data), hashlib.sha256(data).hexdigest())
    if not checkpoint:
        checkpoint.append(data)
    assert data == checkpoint[0]
