"""Exercise the exact UCRT contracts through the generated link boundary."""
import hashlib
import json
from pathlib import Path
from struct import pack_into
import subprocess

import pytest
from test_w64_port import build, gate, generate, fixture, OPT
from imports64 import resolve, entry
from ucrt64 import UCRT

CRT = 'api-ms-win-crt-'


def test_ucrt_iat(tmp_path):
    source = fixture()
    pack_into('<II', source, OPT+112, 0, 0)
    pack_into('<QQ', source, 0x2140, 0x21c0, 0)
    pack_into('<48s', source, 0x2180, b'api-ms-win-crt-math-l1-1-0.dll')
    pack_into('<H8s', source, 0x21c0, 0, b'fma')
    image = tmp_path/'guest.exe'
    image.write_bytes(source)
    gen = tmp_path/'gen'
    meta = generate(image, gen)
    assert [(s['pack'], s['name']) for s in meta['imports']] == [('ucrt', 'fma')]*2
    assert not (meta['unresolved'] or meta['hook_count'] or meta['refused'])
    assert ''.join(p.read_text() for p in gen.glob('iat_*.inc')).count('"fma",w_ucrt') == 2
    batches, _ = build.plan(gen, tmp_path/'game.exe')
    assert '/DW64_UCRT' in build.extension_flags(batches)
    assert 'obj_ucrt' in (tmp_path/'link.rsp').read_text()


@pytest.mark.parametrize('table', ['imports', 'dynamic'])
def test_ucrt_selection(tmp_path, table):
    info = dict(imports=[], dynamic=[], units=[], refused=0, addons='off', hook_count=0)
    for slots in [[], [dict(dll=CRT+'heap-l1-1-0', name='malloc', pack='core')]]:
        info[table] = slots
        (tmp_path/'port.json').write_text(json.dumps(info))
        batches, _ = build.plan(tmp_path, tmp_path/'empty.exe')
        assert 'ucrt' not in batches and '/DW64_UCRT' not in build.extension_flags(batches)
        assert 'obj_ucrt' not in (tmp_path/'link.rsp').read_text()
    for dll, name in UCRT:
        slot = dict(dll=dll.upper()+'.DLL', name=name, pack='ucrt')
        assert resolve(slot['dll'], name) == entry(slot) == 'ucrt'
    info[table] = [dict(dll=CRT+'runtime-l1-1-0', name='system', pack='ucrt')]
    (tmp_path/'port.json').write_text(json.dumps(info))
    assert set(build.groups(tmp_path)) == {'core', 'base', 'w64', 'ucrt'}
    for dll, name in [(CRT+'math-l1-1-0', 'FMA'), (CRT+'runtime-l1-1-0', 'fma'),
                      (CRT+'math-l1-2-0', 'fma'), ('unknown', 'system'), ('ucrtbase', 1)]:
        with pytest.raises(ValueError):
            resolve(dll, name)


@pytest.fixture(scope='module')
def checkpoint():
    return []


@pytest.mark.parametrize('compiler', gate.COMPILERS)
def test_guest_ucrt(tmp_path, compiler, checkpoint):
    slots = [dict(dll=dll, name=name, pack='ucrt') for dll, name in sorted(UCRT) if dll.startswith(CRT)]
    info = dict(imports=slots, units=[], refused=0, addons='off', hook_count=0)
    (tmp_path/'port.json').write_text(json.dumps(info))
    groups = build.groups(tmp_path)
    runtime = [p for k in ('core', 'ucrt') for p in groups[k] if p.name != 'desktop.c']
    args = [*build.extension_flags(groups), '/D_CRT_SECURE_NO_WARNINGS', '/DW64_PORT',
            '/DWIN32_LEAN_AND_MEAN', '/MT', *(f'/I{p}' for p in build.INCLUDES),
            *runtime, *build.KERNELS, Path(__file__).with_name('w64_ucrt.c')]
    (tmp_path/'test.rsp').write_text('\n'.join(f'"{a}"' for a in args))
    version = '14.44' if compiler == 'clang-cl' else compiler
    tool = gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler == 'clang-cl' else 'cl'
    cmd = (f'set "PATH={gate.INSTALLER};%PATH%" && call "{gate.VS}/Auxiliary/Build/vcvars64.bat" '
           f'-vcvars_ver={version} >nul && "{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 '
           '/fp:strict /O1 @test.rsp /Fe:test.exe /link shell32.lib ole32.lib')
    subprocess.run(cmd, shell=True, cwd=tmp_path, check=True, timeout=150)
    (tmp_path/'saves').mkdir()
    subprocess.run([tmp_path/'test.exe'], cwd=tmp_path, check=True, timeout=30)
    assert (tmp_path/'saves/state.bin').read_bytes() == b'abcdef'
    assert not (tmp_path/'escape').exists()
    path = tmp_path/'checkpoint.bin'
    data = path.read_bytes()
    path.unlink()
    print(compiler, len(data), hashlib.sha256(data).hexdigest())
    if not checkpoint:
        checkpoint.append(data)
    assert data == checkpoint[0]
