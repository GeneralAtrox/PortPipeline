"""Differential guest calls with grants, code guards and a native arithmetic oracle."""
from pathlib import Path
from struct import pack_into
import re
import subprocess
import sys

TARGET = Path(__file__).resolve().parents[1]
sys.path[:0] = [str(TARGET),str(TARGET/'tests'),str(TARGET/'port/tools')]
import validate as gate
import w64_build as build
import w64_compile as cc
from gen_win64_x64 import generate
from test_pe64 import fixture, OPT, BASE
from test_w64_locals import block
from x64.interproc import local, solve, ALL


def test_closure():
    graph = {0x1000:local(block('e8fb0f0000 c3')),
             0x2000:local(block('01c8 e8f90f0000 c3',0x2000)),
             0x3000:local(block('660ffec1 e8f7efffff c3',0x3000))}
    value = solve(graph)[0x1000]
    assert value.gpr_in & 3 == 3 and value.gpr_mod & 1
    assert value.xmm_in & 3 == 3 and value.xmm_mod == 1
    assert solve({0x1000:graph[0x1000]})[0x1000] == ALL
    for raw in ('ffd2','ff20','cc','e9fb0f0000'):
        assert solve({**graph,0x3000:local(block(raw,0x3000))})[0x1000] == ALL
    assert local(block('88c8 c3'))[0].gpr_in & 1
    assert not local(block('89c8 c3'))[0].gpr_in & 1


def image(path):
    buf = fixture()
    for index in (0,1,3,9,10,13):
        pack_into('<II',buf,OPT+112+8*index,0,0)
    pack_into('<Q',buf,0x2080,BASE+0x1300)
    for rva,raw in {
        0x1000:'4c8d15f9020000 4901c8 660ffed3 e8ed000000 41ffd2 83e901 75ec c3',
        0x1100:'4801c8 e8f8000000 4801d0 c3',
        0x1200:'4801c8 '*9+'660ffec1 '*10+'c3',
        0x1300:'4883c007 c3'}.items():
        code = bytes.fromhex(raw)
        buf[rva:rva+len(code)] = code
    path.write_bytes(buf)


def test_direct_and_virtual(tmp_path,monkeypatch):
    path=tmp_path/'guest.bin'
    image(path)
    units=[]
    for mode in ('off','auto'):
        monkeypatch.setenv('W64_VERIFY_LEAVES',mode)
        monkeypatch.setenv('W64_CALLS','off' if mode=='off' else 'on')
        out=tmp_path/mode
        info=generate(path,out,arena_mib=16)
        if mode=='auto':
            assert info['calls']['partial']==info['calls']['inline']==1
            body=''.join((out/name).read_text() for name in info['units'])
            assert 'w64_ic(' in body and 'w64_enter(' in body and 'x64_take_leaf(' in body
        else:
            for file in out.glob('*'):
                if file.suffix in ('.c','.inc'):
                    text=re.sub(r'\bx64_([0-9a-f]{9})\b',r'slow_\1',file.read_text())
                    file.write_text(text.replace('WProgram program=', 'WProgram baseline='))
        unit=tmp_path/(mode+'.c')
        unit.write_text(''.join(f'#include "{mode}/{name}"\n' for name in info['units']))
        units.append(unit)
    runtime=build.RUNTIME/'core'
    sources=[*units,runtime/'machine.c',runtime/'heap.c',runtime/'space.c',runtime/'import_log.c',
             TARGET/'tests/w64_calls.c']
    flags=['/nologo','/TC','/std:c11','/W4','/WX','/MT','/arch:AVX2','/fp:strict','/O2',
           '/D_CRT_SECURE_NO_WARNINGS']
    vc=gate.VS/'Auxiliary/Build/vcvars64.bat'
    sums=set()
    for compiler in (*gate.COMPILERS,'thin'):
        clang=compiler in ('clang-cl','thin')
        ver='14.44' if clang else compiler
        env=cc.environment((vc,' -vcvars_ver='+ver))
        tool=gate.VS/'Tools/Llvm/x64/bin/clang-cl.exe' if clang else next(
            (gate.VS/'Tools/MSVC').glob(ver+'*/bin/Hostx64/x64/cl.exe'))
        folder=tmp_path/compiler
        extra=['-flto=thin'] if compiler=='thin' else []
        objects=cc.compile_all(tool,env,[(p,()) for p in sources],folder,[*flags,*extra],
                               build.INCLUDES,1)
        exe=folder/'calls.exe'
        if compiler=='thin':
            build.thin_link(tool,env,exe,objects,[],1)
            rsp=(folder/'link.rsp').read_text()
            assert '/threads:1' in rsp and '/opt:lldltojobs=1' in rsp
        else:
            subprocess.run([str(tool),'/nologo',*objects,f'/Fe{exe}'],cwd=folder,env=env,check=True)
        output=subprocess.check_output([exe],cwd=tmp_path/'auto',text=True,timeout=30)
        print(compiler,output.strip())
        sums.add(output.split()[-1])
    assert len(sums)==1
