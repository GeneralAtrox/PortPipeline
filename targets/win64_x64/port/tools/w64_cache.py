"""Content-addressed Win64 walk records and per-function translation cache.
Nearest existing: w64_compile.py - its object keys apply after C generation.
"""
from contextlib import closing, contextmanager
from hashlib import sha256, file_digest
from importlib.metadata import version
import json
import os
from pathlib import Path
import sqlite3
import sys
import tempfile
from zlib import compress, decompress

from iced_x86 import Instruction
from image64 import read_image, chunks
from modules64 import rebase
from winx64.discover import Function
from w64_discovery import discover

HERE = Path(__file__).resolve().parent
TARGET = HERE.parents[1]
WIDTH = len(Instruction().__getstate__())


def revision(files):
    h = sha256(str((sys.version, version('iced-x86'))).encode())
    for src in sorted(files):
        h.update(src.name.encode()+b'\0'+sha256(src.read_bytes()).digest())
    return h.hexdigest()


def revisions():
    cpu = TARGET.parent/'x64_core/translator/x64'
    walk = revision([*(TARGET/'translator/winx64').glob('*.py'), cpu/'decode.py', cpu/'spin.py',
                     HERE/'image64.py', HERE/'modules64.py', HERE/'w64_parts.py',
                     HERE/'w64_discovery.py', HERE/'w64_cache.py'])
    core = revision([*cpu.glob('*.py'), HERE/'gen_win64_x64.py', HERE/'w64_parts.py',
                     HERE/'w64_lift.py', HERE/'w64_shards.py', HERE/'w64_cache.py'])
    return walk, core


def mapped_hash(pe):
    h = sha256()
    if isinstance(pe.buf, (bytes, bytearray)):
        h.update(pe.buf)
    else:
        # Include sparse positions and virtual length, without expanding zero tails.
        h.update(len(pe.buf).to_bytes(8))
        for pos, data in chunks(pe):
            h.update(pos.to_bytes(8)+len(data).to_bytes(8))
            h.update(data)
    return h.hexdigest()


def encode(f):
    # Fixed-width iced states retain decoder order without executable pickle data.
    header = [f.start, f.evidence, list(f.switches.items()), f.entries,
              sorted(f.noreturn), sorted(f.data_stops)]
    return json.dumps(header).encode()+b'\n'+b''.join(i.__getstate__() for i in f.code.values())


def decode(data):
    header, raw = data.split(b'\n', 1)
    pc, evidence, switches, entries, stops, data_stops = json.loads(header)
    f = Function(pc, evidence, switches=dict(switches), entries=tuple(entries),
                 noreturn=frozenset(stops), data_stops=frozenset(data_stops))
    for j in range(0, len(raw), WIDTH):
        i = Instruction()
        i.__setstate__(raw[j:j+WIDTH])
        f.code[i.ip] = i
    return f


def populate(db, pe):
    db.execute('CREATE TABLE walk (pc INTEGER, candidate INTEGER, body BLOB)')
    candidates = set()

    def save(f, candidate):
        if f is None:
            db.execute('INSERT INTO walk VALUES(NULL,0,NULL)')
            return
        if candidate:
            candidates.add(f.start)
        db.execute('INSERT INTO walk VALUES(?,?,?)', (f.start, candidate, encode(f)))

    stats, required, census = discover(pe, save)
    db.execute('CREATE TABLE summary (data TEXT)')
    db.execute('INSERT INTO summary VALUES(?)', (json.dumps([
        stats, sorted(required), sorted(candidates & census.original),
        sorted(candidates & census.original_calls)]),))
    db.commit()


def digest(path):
    with path.open('rb') as stream:
        return file_digest(stream, 'sha256').digest()


def walk_file(path, key, source, pe=None, persistent=True):
    """Publish only complete walks. Readers skip torn/corrupted records."""
    stamp = path.with_suffix('.sha256')
    if persistent and stamp.exists() and path.exists() and stamp.read_bytes() == digest(path):
        return True
    if pe is None:
        pe = read_image(source)
        if pe.digest != key[1]:
            raise ValueError('image changed during discovery')
        rebase(pe, key[2])
    with tempfile.TemporaryDirectory(dir=path.parent) as tmp:
        pending = Path(tmp)/'walk'
        with closing(sqlite3.connect(pending)) as db:
            db.execute('PRAGMA journal_mode=OFF')
            populate(db, pe)
        if not persistent:
            os.replace(pending, path)
            return False
        check = Path(tmp)/'sha'
        check.write_bytes(digest(pending))
        os.replace(pending, path)
        os.replace(check, stamp)
    return False


@contextmanager
def walks(modules, pool, cache):
    """Bound live decoded data to a module writer and a few in-flight batches."""
    with tempfile.TemporaryDirectory() as temp:
        folder = Path(cache) if cache else Path(temp)
        folder.mkdir(parents=True, exist_ok=True)
        rev, core = revisions()
        pending = {}
        for name, pe in modules.items():
            key = (rev, pe.digest, pe.base)
            path = folder/(sha256(repr(key).encode()).hexdigest()+'.walk')
            if pool and len(modules)>1:
                future = pool.submit(walk_file, path, key, pe.source, None, bool(cache))
            else:
                walk_file(path, key, None, pe, bool(cache))
                future = None
            pending[name] = path, future
        yield pending, core


@contextmanager
def bodies(cache, core, pe):
    if not cache:
        yield None
        return
    path = Path(cache)/f'{core}-{mapped_hash(pe)}.sqlite'
    with closing(sqlite3.connect(path, timeout=120)) as db:
        db.execute('CREATE TABLE IF NOT EXISTS lift (pc INTEGER, meta BLOB, data BLOB, '
                   'PRIMARY KEY(pc,meta)) WITHOUT ROWID')
        with db:
            yield db


def lookup(db, key):
    if db is not None:
        row = db.execute('SELECT data FROM lift WHERE pc=? AND meta=?', key).fetchone()
        if row and sha256(row[0][32:]).digest() == row[0][:32]:
            return json.loads(decompress(row[0][32:]))


def store(db, key, value):
    if db is not None:
        raw = compress(json.dumps(value, separators=(',', ':')).encode(), 1)
        db.execute('INSERT OR REPLACE INTO lift VALUES(?,?,?)', (*key, sha256(raw).digest()+raw))
