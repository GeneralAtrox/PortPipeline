"""Generated Win64 code and table boundaries, including the real object cache."""
from pathlib import Path
from struct import pack_into
import subprocess

import pytest
from test_pe64 import BASE, OPT, fixture
from test_w64_port import build, gate, generate
from test_w64_calls import image
import gen_win64_x64 as gen
import w64_compile as cc
import w64_shards as shards


def test_packing():
    original = ['x++;','y--;','{','a();','b();','}']*200
    assert shards.dense(original)==['x++; y--; { a(); b(); }']*200
    for boundary in ('#pragma warning(push)','// comment','a'*2048):
        assert shards.dense([boundary,'b();'])==[boundary,'b();']
    emitted = {}
    writer = shards.Shards(emitted.__setitem__,None)
    for i in range(160):
        writer.add(str(i),original[:30],{i})
    writer.flush()
    assert 2<len(emitted)<10
    assert all(len(lines)<=400 for lines in emitted.values())
    assert sorted(pc for pcs in writer.targets.values() for pc in pcs)==list(range(160))


def test_disconnected_unwind_fragments(tmp_path):
    raw = fixture()
    for directory in (0,1,9,10,13):
        pack_into('<II',raw,OPT+112+8*directory,0,0)
    # Two waves of internal calls plus a relocated pointer. None of these
    # blocks is reachable by fallthrough from the containing unwind root.
    raw[0x1000:0x1006] = bytes.fromhex('e8 0b000000 c3')
    raw[0x1010:0x1016] = bytes.fromhex('e8 03000000 c3')
    raw[0x1018] = raw[0x1020] = 0xc3
    pack_into('<Q',raw,0x2080,BASE+0x1020)
    path = tmp_path/'synthetic.bin'
    path.write_bytes(raw)
    out = tmp_path/'gen'
    info = generate(path,out)
    assert info['functions']==1 and info['entries']==7
    text = (out/'entry_0.inc').read_text()
    for off in (0x1000,0x1005,0x1010,0x1015,0x1018,0x1020,0x1030):
        assert text.count(f'{{0x{BASE+off:x}ull,')==1

    # A pointer into an instruction must still fail the closure check.
    pack_into('<Q',raw,0x2080,BASE+0x1001)
    path.write_bytes(raw)
    with pytest.raises(ValueError,match='missing dispatch'):
        generate(path,tmp_path/'bad')


def test_nested_budget_and_cache(tmp_path,monkeypatch):
    a,b,c = [tmp_path/name for name in ('unit_a.c','unit_b.c','program.c')]
    for p in (a,b,c):
        p.write_text('int x;')
    a.write_text('#include "next_a.inc"\n')
    (tmp_path/'next_a.inc').write_text('#include "inner.inc"\n')
    inner = tmp_path/'inner.inc'
    inner.write_text('int a;')
    out = tmp_path/'bundles'
    with pytest.raises(ValueError,match='positive'):
        cc.bundles([a,b,c],out,0)
    with monkeypatch.context() as patch:
        patch.setattr(cc,'CODE_LIMIT',a.stat().st_size+(tmp_path/'next_a.inc').stat().st_size+6)
        assert len(cc.bundles([a,b,c],out,16))==3
        inner.write_text('int aa;')
        with pytest.raises(ValueError,match='exceed'):
            cc.bundles([a,b,c],out,16)
    items = cc.bundles([a,b,c],out,16)
    assert len(items)==2 and inner in items[0][1] and items[1][0]==c
    calls = []

    def compiler(args,**kwargs):
        calls.append(args[-2])
        Path(args[-1][3:]).write_bytes(b'obj')
        return subprocess.CompletedProcess(args,0,'','')

    monkeypatch.setattr(subprocess,'run',compiler)
    for expected in (2,0,1):
        if expected==1:
            inner.write_text('int bb;')
        calls.clear()
        cc.compile_all(Path(__file__),{},items,tmp_path/'obj',[],[],1)
        assert len(calls)==expected
    assert calls==[str(items[0][0])]


@pytest.mark.parametrize('compiler',gate.COMPILERS)
def test_paged_dispatch(tmp_path,monkeypatch,compiler):
    # Force the second entry and relocation pages without a large guest.
    def entries(table,cacheable,emit,rows):
        symbol=next(iter(table.values()))
        table.update((0x200000000+2*i,symbol) for i in range(shards.ENTRY_COUNT+1))
        cacheable.add(max(table))
        return shards.dispatch(table,cacheable,emit,rows)

    def reloc(values,emit,rows):
        values[:]=list(range(shards.RELOC_COUNT+1))
        return shards.relocations(values,emit,rows)

    monkeypatch.setattr(gen,'dispatch',entries)
    monkeypatch.setattr(gen,'relocations',reloc)
    path=tmp_path/'synthetic.bin'
    image(path)
    out=tmp_path/'gen'
    info=generate(path,out)
    assert all(len(p.read_text().splitlines())<=400 for p in out.iterdir() if p.suffix in ('.c','.inc'))
    items=cc.bundles([out/name for name in info['units']],tmp_path/'bundles',16)
    tables=[src for src,_ in items if src.name.startswith(('entries_','reloc_'))]
    assert len(tables)==4
    exe=tmp_path/'out'/'dry.exe'
    build.build(out,exe,None,plan_only=True,compiler='clang-cl')
    assert 'obj_core' in (exe.parent/'link.rsp').read_text()
    plan=(exe.parent/'clang-link.rsp').read_text()
    assert all(cc.target(src) in plan for src in tables)
    assert not exe.exists() and not (exe.parent/'obj_clang').exists()
    # Link the table objects independently with ABI-compatible dummy targets.
    decls=set()
    for source in out.glob('decl_*.inc'):
        decls.update(source.read_text().replace(';',';\n').splitlines())
    harness=tmp_path/'lookup.c'
    harness.write_text('#include <assert.h>\n#include "w64.h"\n'+
        '\n'.join(d.replace('X64Cpu*);','X64Cpu *c){(void)c;}') for d in sorted(decls) if d)+r"""
extern const WProgram program;
int main(void)
{
    const WProgram *p=&program;
    u64 last=0x200000000ull+2*W_ENTRY_COUNT;
    assert(p->pages && !p->code && p->reloc_pages && !p->relocs);
    assert(p->reloc_pages[1][0]==W_RELOC_COUNT);
    for(u32 i=0;i<=W_ENTRY_COUNT;i++){
        u64 pc=0x200000000ull+2*i;
        const WEntry *v=w_lookup_code(p,pc,0);
        assert(v && v->pc==pc && v->run);
        assert(!w_lookup_code(p,pc+1,0));
        assert((w_lookup_code(p,pc,1)!=NULL)==(pc==last));
    }
    return 0;
}
""")
    vc=gate.VS/'Auxiliary/Build/vcvars64.bat'
    ver='14.44' if compiler=='clang-cl' else compiler
    env=cc.environment((vc,' -vcvars_ver='+ver))
    tool=cc.clang(env) if compiler=='clang-cl' else next(
        (gate.VS/'Tools/MSVC').glob(ver+'*/bin/Hostx64/x64/cl.exe'))
    flags=['/nologo','/TC','/std:c11','/W4','/WX','/MT','/arch:AVX2','/fp:strict','/O2']
    sources=[(src,deps) for src,deps in items if src in tables or src.name=='program.c']
    objects=cc.compile_all(tool,env,[*sources,(harness,())],tmp_path/'obj',flags,build.INCLUDES,1)
    subprocess.run([tool,'/nologo',*objects,'/Fe:lookup.exe'],env=env,cwd=tmp_path,check=True)
    subprocess.run([tmp_path/'lookup.exe'],cwd=tmp_path,check=True,timeout=10)
