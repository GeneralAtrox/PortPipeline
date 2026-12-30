"""Non-runnable PE fixtures. Only the translated synthetic code is executed."""
import hashlib
import json
from pathlib import Path
from struct import pack_into
import subprocess

import pytest
from test_w64_port import fixture, OPT, BASE, gate, generate, build, resolve
from modules64 import dependencies, layout
from image64 import write_image


def images(root):
    main = root/'app.exe'
    buf = fixture()
    pack_into('<II',buf,OPT+112,0,0)
    pack_into('<H',buf,134,4)
    pack_into('<I',buf,OPT+56,0x38000000)
    pack_into('<8sIIII12xI',buf,OPT+320,b'.bss',8192,0x30000000,0,0,0xc0000080)
    pack_into('<8sIIII12xI',buf,OPT+360,b'.data',4096,0x37fff000,512,len(buf),0xc0000040)
    buf.extend(bytes(512))
    pack_into('<I',buf,0x3000,0x11223344)
    pack_into('<Q',buf,0x2150,(1<<63)+8)
    main.write_bytes(buf)
    for name in ('x','y'):
        buf = fixture()
        for i in (1,13):
            pack_into('<II',buf,OPT+112+8*i,0,0)
        # EAT base 5. Ordinal 6 is a hole. Named abc aliases ordinal 5.
        pack_into('<I',buf,0x2314,4)
        pack_into('<4I',buf,0x2330,0x1300,0,0x2800,0x2360)
        pack_into('32s',buf,0x2360,b'kernel32.GetCurrentProcessId')
        pack_into('<I',buf,OPT+240+40+36,0xc0000040)
        pack_into('<Q',buf,0x2800,123)
        buf[0x1300:0x1306] = bytes.fromhex('b82a000000 c3')
        if name=='x':
            pack_into('<4I',buf,0x2330,0x2350,0,0x2358,0x2360)
            pack_into('8s8s8s',buf,0x2350,b'Y.#5',b'y.#7',b'y.#8')
        (root/(name+'.dll')).write_bytes(buf)
    return main


def test_guest_identity(tmp_path):
    main = images(tmp_path)
    paths = dependencies([main],tmp_path)
    mods,order,slots = layout(paths,False)
    assert order==['y.dll','x.dll','app.exe']
    assert [s.get('kind',s['pack']) for s in slots]==['code','data','core']*2
    assert resolve('X.DLL','abc',guests=mods)=='guest'
    assert resolve('x.dll',8,guests=mods)=='core'
    assert resolve('kernel32.dll','GetCurrentProcessId')=='core'
    for bad in (4,6,9,'5','ABC'):
        with pytest.raises(ValueError,match='guest export'):
            resolve('x.dll',bad,guests=mods)
    mods['y.dll'].exports[7]='x.#7'
    with pytest.raises(ValueError,match='cyclic'):
        resolve('X.dll',7,guests=mods)
    mods['y.dll'].exports[7]='d3d12.#102'
    assert resolve('X.dll',7,guests=mods)=='d3d12'
    mods['y.dll'].exports[7]='x.#6'
    with pytest.raises(ValueError,match='guest export'):
        resolve('x.dll',7,guests=mods)


def test_proven_companion_wins(tmp_path):
    main = images(tmp_path)
    buf = bytearray(main.read_bytes())
    pack_into('16s',buf,0x2180,b'kernel32.dll')
    pack_into('24s',buf,0x2192,b'GetCurrentProcessId')
    pack_into('<Q',buf,0x2148,0)
    main.write_bytes(buf)
    dll = tmp_path/'kernel32.dll'
    buf = bytearray((tmp_path/'y.dll').read_bytes())
    pack_into('24s',buf,0x2192,b'GetCurrentProcessId')
    pack_into('<I',buf,0x233c,0)
    dll.write_bytes(buf)
    main = main.rename(tmp_path/'Test Game.exe')
    info,groups = build.static_plan([main,dll],tmp_path/'plan')
    assert all(s['pack']=='guest' for s in info['imports'])
    assert set(groups)=={'core','base','w64'}
    with pytest.raises(ValueError,match='static import plan'):
        build.build(tmp_path/'plan',tmp_path/'a.exe',None)


def test_sparse_relocated_dll(tmp_path):
    main = images(tmp_path)
    large = bytearray(main.read_bytes())
    small = bytearray((tmp_path/'y.dll').read_bytes())
    # A second explicit root, mapped after an ordinary non-sparse PE.
    for i in (1,13):
        pack_into('<II',large,OPT+112+8*i,0,0)
    main.write_bytes(small)
    dll = tmp_path/'large.dll'
    dll.write_bytes(large)
    mods,_,_ = layout([main,dll],False,roots=[dll])
    pe = mods[dll.name]
    assert pe.word(0x2080,'Q')==BASE+0x11100
    assert pe.buf[0x2081]==0x11
    size,spans,_ = write_image(tmp_path/'image.bin',mods)
    assert size==0x38010000 and spans[-1]==[0x3800f000,512]
    assert (tmp_path/'image.bin').stat().st_size<32768


@pytest.mark.parametrize('field', ['target','name','kind','forwarded_from'])
def test_build_rechecks_eat(tmp_path,field):
    gen = tmp_path/'gen'
    info = generate(images(tmp_path),gen,guest_dir=tmp_path)
    slot = info['imports'][1]
    slot[field] = dict(target=slot['target']+1,name=6,kind='code',
                       forwarded_from=[('x.dll',5)])[field]
    (gen/'port.json').write_text(json.dumps(info))
    with pytest.raises(ValueError):
        build.sources(gen)


def test_build_rejects_unproven_dynamic_guest(tmp_path):
    gen = tmp_path/'gen'
    info = generate(images(tmp_path),gen,guest_dir=tmp_path)
    info['dynamic'].append(dict(dll='y.dll',name=6,pack='guest',kind='code',target=1))
    (gen/'port.json').write_text(json.dumps(info))
    with pytest.raises(ValueError):
        build.sources(gen)


def test_build_checks_image(tmp_path):
    gen = tmp_path/'gen'
    info = generate(images(tmp_path),gen,guest_dir=tmp_path)
    image = gen/'image.bin'
    data = image.read_bytes()
    image.write_bytes(data[:-1])
    with pytest.raises(ValueError,match='image.bin size'):
        build.sources(gen)
    image.write_bytes(data)
    info['image_spans'][1][0] = 1
    (gen/'port.json').write_text(json.dumps(info))
    with pytest.raises(ValueError,match='image span'):
        build.sources(gen)


@pytest.fixture(scope='module')
def checkpoint():
    return []


@pytest.mark.parametrize('compiler',gate.COMPILERS)
def test_sparse_companion_f6(tmp_path,compiler,checkpoint):
    gen = tmp_path/'gen'
    info = generate(images(tmp_path),gen,guest_dir=tmp_path,arena_mib=32)
    assert info['modules'][0]['length']==896<<20
    assert (gen/'image.bin').stat().st_size==sum(n for _,n in info['image_spans'])<40000
    assert not info['unresolved'] and not info['refused'] and not info['hook_count']
    batches,_ = build.plan(gen,tmp_path/'out/test.exe')
    runtime = [p for p in batches['core'] if p.name!='desktop.c']
    args = ['/D_CRT_SECURE_NO_WARNINGS','/DW64_PORT','/DWIN32_LEAN_AND_MEAN','/MT',
            *(f'/I{d}' for d in build.INCLUDES),*runtime,*batches['w64'],
            Path(__file__).with_name('w64_companion.c')]
    (gen/'test.rsp').write_text('\n'.join(f'"{x}"' for x in args))
    ver = '14.44' if compiler=='clang-cl' else compiler
    tool = gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if compiler=='clang-cl' else 'cl'
    cmd = (f'set "PATH={gate.INSTALLER};%PATH%" && call "{gate.VS}/Auxiliary/Build/vcvars64.bat" '
           f'-vcvars_ver={ver} >nul && "{tool}" /nologo /TC /std:c11 /W4 /WX /arch:AVX2 '
           '/fp:strict /O1 @test.rsp /Fe:test.exe /link shell32.lib ole32.lib')
    subprocess.run(cmd,shell=True,cwd=gen,check=True)
    subprocess.run([gen/'test.exe'],cwd=gen,check=True,timeout=30)
    data = (gen/'snap.bin').read_bytes()
    print(compiler,len(data),hashlib.sha256(data).hexdigest())
    if not checkpoint:
        checkpoint.append(data)
    assert data==checkpoint[0]
