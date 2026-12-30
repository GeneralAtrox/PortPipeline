"""Translate a synthetic PE with no exports. Only the generated C is executed."""
from pathlib import Path
from struct import pack_into
import subprocess
import hashlib
import json
import pytest

from test_w64_port import fixture, OPT, BASE, build, gate, generate


def callbacks(path):
    buf=fixture()
    for i in (0,1,9,10,13):
        pack_into('<II',buf,OPT+112+8*i,0,0)
    # LEA rax,[leaf1]; CALL rax; JMP [relocated leaf2]. No direct edges.
    buf[0x1000:0x100f]=bytes.fromhex('488d05 fc050000 ffd0 ff25 71100000')
    buf[0x1603:0x1609]=bytes.fromhex('b829000000 c3')
    buf[0x1705:0x1708]=bytes.fromhex('ffc0 c3')
    pack_into('<Q',buf,0x2080,BASE+0x1705)
    path.write_bytes(buf)


def test_writable_dir64(tmp_path):
    path=tmp_path/'data.bin'
    callbacks(path)
    buf=bytearray(path.read_bytes())
    section=OPT+240+40
    pack_into('<8s',buf,section,b'.data')
    pack_into('<I',buf,section+36,0xc0000040)
    path.write_bytes(buf)
    gen=tmp_path/'gen'
    generate(path,gen)
    entries=''.join(p.read_text() for p in gen.glob('entry_*.inc'))
    assert hex(BASE+0x1705)+'ull' in entries


def test_weak_data_reference(tmp_path):
    path=tmp_path/'factorio.exe'
    callbacks(path)
    buf=bytearray(path.read_bytes())
    # A reference into its own displacement, then an unaligned pointer into
    # zero-filled executable padding. Neither is a valid callable entry.
    buf[0x1000:0x100f]=bytes.fromhex('488d05 fcffffff 488d15 f3070000 c3')
    path.write_bytes(buf)
    info=generate(path,tmp_path/'gen')
    assert info['arena_mib']==2048 and not info['modules'][0]['lea_extra']
    assert generate(path,tmp_path/'custom',arena_mib=3072)['arena_mib']==3072
    manifest=tmp_path/'gen/port.json'
    manifest.write_text(json.dumps(dict(info,arena_mib=8192)))
    with pytest.raises(ValueError):
        build.sources(manifest.parent)
    with pytest.raises(ValueError):
        generate(path,tmp_path/'bad',arena_mib=4097)


@pytest.fixture(scope="module")
def wide_reference():
    return []


@pytest.mark.parametrize('compiler',gate.COMPILERS)
def test_sparse_startup(tmp_path,compiler,wide_reference):
    path=tmp_path/'witcher3.exe'
    callbacks(path)
    gen=tmp_path/'gen'
    info=generate(path,gen)
    assert info['arena_mib']==4096 and info['modules'][0]['lea_extra']==1
    assert not info['refused'] and not info['unresolved'] and not info['hook_count']
    packs=('core','gdi','ui','winapi')
    runtime=[p for p in build.pack_sources(packs) if p.name!='desktop.c']
    sources=[*runtime,*build.KERNELS,*gen.glob('*.c'),Path(__file__).with_name('w64_sparse.c')]
    # The fixture covers sparse reservations inside the arena, so it has no far space.
    args=['/D_CRT_SECURE_NO_WARNINGS','/DW64_PORT','/DWIN32_LEAN_AND_MEAN','/DW64_SPACE_GIB=0','/MT',
          *(f'/I{d}' for d in build.INCLUDES),*sources]
    (gen/'test.rsp').write_text('\n'.join(f'"{x}"' for x in args))
    ver='14.44' if compiler=='clang-cl' else compiler
    tool=gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler=='clang-cl' else 'cl'
    cmd=(f'set "PATH={gate.INSTALLER};%PATH%" && call "{gate.VS}/Auxiliary/Build/vcvars64.bat" -vcvars_ver={ver} >nul && '
         f'"{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 /fp:strict /O1 @test.rsp /Fe:test.exe /link shell32.lib')
    subprocess.run(cmd,shell=True,cwd=gen,check=True)
    subprocess.run([gen/'test.exe'],cwd=gen,check=True,timeout=120)
    state=(gen/'wide.bin').read_bytes()
    print(compiler,'wide F6',len(state),hashlib.sha256(state).hexdigest())
    if not wide_reference:
        wide_reference.append(state)
    assert state==wide_reference[0]
    for data in (gen/'data',tmp_path/'custom-data'):
        data.mkdir()
        for mode in ('write','read'):
            subprocess.run([gen/'test.exe',data,mode],cwd=gen,check=True,timeout=10)
        assert (data/'saves/User/config.ini').read_bytes()==(144).to_bytes(4,'little')
        assert (data/'saves/User/slot.sav').read_bytes()==(123456).to_bytes(4,'little')
    assert not (gen/'saves/User/config.ini').exists()
    assert not (gen/'saves/User/slot.sav').exists()
