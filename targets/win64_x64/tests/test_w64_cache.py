"""Byte equivalence across job counts, cache hits and each invalidation boundary."""
from contextlib import closing
import sqlite3
import subprocess
import sys

import pytest
from test_w64_calls import image
import gen_win64_x64 as gen
import w64_cache as cache
import w64_lift as lifting
from modules64 import rebase


def files(out):
    return {p.name:p.read_bytes() for p in out.iterdir()}


def test_reuse(tmp_path, monkeypatch):
    path, store = tmp_path/'fixture.exe', tmp_path/'cache'
    image(path)
    gen.generate(path, tmp_path/'plain', jobs=1)
    gen.generate(path, tmp_path/'cold', jobs=2, cache_dir=store)
    def unexpected(*args):
        pytest.fail('repeated a cached walk or lift')
    monkeypatch.setattr(cache, 'discover', unexpected)
    monkeypatch.setattr(lifting, 'chunks', unexpected)
    monkeypatch.setattr(lifting, 'verified_leaf', unexpected)
    gen.generate(path, tmp_path/'warm', jobs=1, cache_dir=store)
    assert files(tmp_path/'plain') == files(tmp_path/'cold') == files(tmp_path/'warm')


def test_incremental(tmp_path, monkeypatch):
    path, store = tmp_path/'fixture.exe', tmp_path/'cache'
    image(path)
    walks, lifts = [], []
    discover, chunks = cache.discover, lifting.chunks
    def walk(p, save):
        walks.append(p.digest)
        return discover(p, save)
    def lift(f, *args, **kwargs):
        lifts.append(f.start)
        return chunks(f, *args, **kwargs)
    monkeypatch.setattr(cache, 'discover', walk)
    monkeypatch.setattr(lifting, 'chunks', lift)
    def run(name):
        lifts.clear()
        gen.generate(path, tmp_path/name, cache_dir=store)
        return files(tmp_path/name)
    plain = run('first')
    count = len(lifts)
    assert count>1 and len(walks)==1
    with closing(sqlite3.connect(next(store.glob('*.sqlite')))) as db:
        db.execute('DELETE FROM lift WHERE pc=(SELECT min(pc) FROM lift)')
        db.commit()
    assert run('delta')==plain and len(lifts)==1 and len(walks)==1
    rev, core = cache.revisions()
    monkeypatch.setattr(cache,'revisions',lambda: (rev+'1',core))
    assert run('walk')==plain and len(walks)==2 and not lifts
    monkeypatch.setattr(cache,'revisions',lambda: (rev+'1',core+'1'))
    assert run('core')==plain and len(lifts)==count and len(walks)==2
    monkeypatch.setenv('W64_REGISTER_FRAMES','off')
    assert run('flags')!=plain and lifts and len(walks)==2
    raw = bytearray(path.read_bytes())
    raw[0x1303] += 1
    path.write_bytes(raw)
    run('bytes')
    assert len(walks)==3 and len(lifts)==count
    pe = cache.read_image(path)
    original = cache.mapped_hash(pe)
    rebase(pe,pe.base+0x10000)
    assert cache.mapped_hash(pe)!=original
    with cache.walks({'fixture.exe':pe},None,store):
        assert len(walks)==4


def test_cli(tmp_path, monkeypatch):
    path, store = tmp_path/'fixture.exe', tmp_path/'cache'
    image(path)
    monkeypatch.setenv('W64_GEN_CACHE',str(store))
    monkeypatch.setenv('W64_GEN_JOBS','2')
    cmd = [sys.executable,gen.__file__,path]
    subprocess.run([*cmd,tmp_path/'plain','--no-cache'],check=True)
    assert not store.exists()
    subprocess.run([*cmd,tmp_path/'cold','--jobs','1'],check=True)
    assert list(store.glob('*.sqlite'))
    assert files(tmp_path/'plain')==files(tmp_path/'cold')
    with pytest.raises(ValueError,match='positive'):
        gen.generate(path,tmp_path/'bad',jobs=0)


def test_switch_record():
    from struct import pack_into
    from test_pe64 import fixture, PE, BASE, Discovery
    raw = fixture()
    code = bytes.fromhex('83f901 7717 488d151c000000 4863048a 4801d0 ffe0')
    raw[0x1000:0x1000+len(code)] = code
    raw[0x101c:0x101f] = b'\xc3'*3
    pack_into('<ii', raw, 0x1028, -11, -10)
    walk = Discovery(PE(raw))
    f = walk.functions[BASE+0x1000]
    restored = cache.decode(cache.encode(f))
    assert restored.switches == f.switches and list(f.switches.values()) == [[BASE+0x101d,BASE+0x101e]]
    assert list(gen.chunks(f)) == list(gen.chunks(restored))


def test_pinned_binding_checks(monkeypatch):
    from hashlib import sha256
    import json
    import verify_w64_plans as verifier
    main = dict(name='test.exe',sha256='test',base=0x140000000,length=16384,functions=3)
    slot = dict(module=main['name'],dll='kernel32.dll',name='Sleep',rva=8192,pack='core')
    plan = dict(modules=[main],imports=[slot],dynamic=[],guest_exports={},
                addons='off',hook_count=0,unresolved=0,refused=0)
    data = [[('test.exe','test',0x140000000,16384)],[slot],[],{}]
    pin = sha256(json.dumps(data,sort_keys=True).encode()).hexdigest()
    monkeypatch.setattr(verifier,'PINS',{'test.exe':(3,pin)})
    assert verifier.validate(plan)=='test.exe'
    for field in ('hook_count','refused','unresolved'):
        with pytest.raises(ValueError):
            verifier.validate(dict(plan,**{field:1}))
    with pytest.raises(ValueError,match='root count'):
        verifier.validate(dict(plan,modules=[dict(main,functions=4)]))
    for change in (dict(rva=8200),dict(name='ExitProcess'),dict(pack='unresolved')):
        with pytest.raises(ValueError,match='binding evidence'):
            verifier.validate(dict(plan,imports=[dict(slot,**change)]))
