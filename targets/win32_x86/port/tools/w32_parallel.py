"""Ordered Win32 generation. Cache local proofs only, never solved call graph facts.
Nearest existing: w32_compile shares compiler dependency stamps across builds.
"""
from concurrent.futures import ProcessPoolExecutor
from contextlib import nullcontext, closing
from collections import deque
from hashlib import sha256
import json
import os
from pathlib import Path
import sqlite3
import tempfile
import time
import zipfile

from w32_discover import TARGET, Workspace, discover
from winx86 import func, mutable, pe
from w32_flow import Program, Step
from w32_tables import Writer
from w32_shards import compact

FILES = ("image.bin", "image.json", "catalog_inputs.json", "project.json", "import_names.c",
         "state/catalog.json", "state/code_ranges.txt", "state/function_bodies.txt")


def revision(paths):
    h = sha256()
    for path in sorted(paths):
        h.update(path.relative_to(TARGET.parent).as_posix().encode())
        h.update(sha256(path.read_bytes()).digest())
    h.update(os.getenv("XBX86_SETJMP", "").encode())
    return h.hexdigest()


def revisions():
    common = [*TARGET.glob("translator/winx86/*.py"),
              *TARGET.parent.glob("x86_core/translator/x86core/*.py"), Path(__file__)]
    discovery = [*TARGET.glob("tools/*.py"), TARGET/"port/tools/w32_discover.py",
                 TARGET.parent/"x86_core/tools/kit_catalog.py"]
    lift = [TARGET/"port/tools"/f"w32_{n}.py" for n in ("flow", "fast", "fsw", "access", "leaf", "tables")]
    return revision(common + discovery), revision(common + lift)


def pool(jobs, **kwargs):
    return ProcessPoolExecutor(jobs, **kwargs) if jobs > 1 else nullcontext(None)


def ordered(workers, jobs, fn, batches):
    """Bound queued bodies and out-of-order results on large images."""
    if not workers:
        yield from map(fn, batches)
        return
    queue = deque()
    for batch in batches:
        queue.append(workers.submit(fn, batch))
        if len(queue) >= 3*jobs:
            yield queue.popleft().result()
    for future in queue:
        yield future.result()


def restore(path, exe, out):
    with zipfile.ZipFile(path) as archive:
        files = {name: archive.read(name) for name in FILES if name in archive.namelist()}
    for name in FILES[:3]:
        if name not in files:
            raise ValueError("incomplete discovery cache")
    # The same DLL may have been shipped under another basename.
    for name, data in files.items():
        dest = out/name
        if name == "project.json" and dest.exists():
            continue
        if name in ("image.json", "project.json"):
            info = json.loads(data)
            if name == "image.json":
                info["title"] = exe.stem
            else:
                info.update(name=exe.stem, ghidra_name="".join(c if c.isalnum() else "_" for c in exe.stem))
            data = json.dumps(info, indent=1 if b"\n" in data else None).replace("\n", os.linesep).encode()
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data)


def module(task):
    exe, out, base, cache = task
    if cache is None:
        discover(exe, out, load_base=base)
        return
    start = time.perf_counter()
    digest = sha256(exe.read_bytes()).hexdigest()
    path = cache/f"{digest}-{base}.zip"
    try:
        restore(path, exe, out)
        print(f"Discovery hit {exe.name} {time.perf_counter()-start:.3f}s", flush=True)
        return
    except (OSError, ValueError, zipfile.BadZipFile):
        pass
    # Build in isolation so no pre-existing project metadata enters the cache.
    cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=cache) as scratch:
        root = Path(scratch)
        ws = discover(exe, root, load_base=base)
        if ws.info["exe_sha256"] != digest:
            raise ValueError("PE changed during discovery")
        temp = root/"entry.zip"
        with zipfile.ZipFile(temp, "w") as archive:
            for name in FILES:
                if (root/name).exists():
                    archive.write(root/name, name)
        restore(temp, exe, out)
        temp.replace(path)


def discover_all(entries, jobs, cache):
    if cache is None and (jobs == 1 or len(entries) == 1):
        return [discover(exe, out, load_base=base) for exe, out, base in entries]
    with pool(min(jobs, len(entries))) as workers:
        list((workers.map if workers else map)(module, [(*e, cache) for e in entries]))
    return [Workspace(out) for _, out, _ in entries]


def lift(ws, addr):
    result = func.translate(ws, addr)
    if not result.c:
        return None, result.blockers
    setter = ws.sealed_ends.get(addr, addr)-addr
    if ws.functions[addr]["source"] == "call+displacement-setter":
        end, _ = mutable.prove(ws.buf, ws.base, pe.section_of(ws.info, addr), addr)
        if sum(ins.size for ins in result.walk.insns.values()) != end-addr:
            raise ValueError("incomplete displacement setter")
        setter = end-addr
    local = Program()
    Writer.inspect(local, addr, result, ())
    rows = [tuple(getattr(s, k) for k in Step.__slots__) for s in local.functions[addr]]
    return result.c, setter, local.leaves.get(addr), rows, local.fused[addr], local.exits[addr]


def unpack(row):
    step = Step()
    for name, value in zip(Step.__slots__, row, strict=True):
        setattr(step, name, value)
    return step


def initialize(work):
    global _work
    _work = work


def translate(batch):
    index, addresses = batch
    return [lift(_work[index], addr) for addr in addresses]


def keys(ws):
    # A lift can consult other roots, loop ownership, sealed entries and
    # import kinds. Include those dependencies without hashing unrelated names.
    context = sha256(json.dumps([ws.base, ws.sections, ws.imports, ws.sealed_ends,
        [(a, f.get("loop_owner"), f.get("source") == "call+displacement-setter")
         for a, f in ws.functions.items()], sorted(ws.boundaries)], sort_keys=True).encode())
    for addr in ws.starts:
        h = context.copy()
        h.update(json.dumps(ws.functions[addr], sort_keys=True).encode())
        yield addr, h.digest()


def lookup(db, mapped, addr, meta):
    row = db.execute("SELECT digest, body FROM lifts WHERE image=? AND addr=? AND meta=?",
                     (mapped, addr, meta)).fetchone()
    if row and sha256(row[1]).digest() == row[0]:
        return json.loads(row[1])


def analyse(work, writer, jobs, cache):
    program = writer.program = Program()
    program.opaque.update(writer.saves)
    program.checked = writer.setters.keys()
    bodies, refused, missing, batches = {}, {}, {}, []
    if cache:
        cache.parent.mkdir(parents=True, exist_ok=True)
    with closing(sqlite3.connect(cache or ":memory:", timeout=120)) as db:
        db.execute("CREATE TABLE IF NOT EXISTS lifts (image BLOB, addr INTEGER, meta BLOB, "
                   "digest BLOB, body BLOB, PRIMARY KEY(image, addr, meta))")
        hits = {}
        for i, ws in enumerate(work):
            mapped = sha256(ws.buf).digest()
            todo = []
            for addr, meta in keys(ws):
                entry = lookup(db, mapped, addr, meta) if cache else None
                if entry:
                    hits[addr] = entry
                else:
                    missing[addr] = mapped, meta
                    todo.append(addr)
            batches.extend((i, todo[j:j+64]) for j in range(0, len(todo), 64))
        print(f"Lift hits {len(hits)}, misses {len(missing)}", flush=True)
        with pool(min(jobs, len(batches)), initializer=initialize, initargs=(work,)) as workers:
            if workers:
                results = ordered(workers, jobs, translate, batches)
            else:
                results = ([lift(work[i], a) for a in group] for i, group in batches)
            fresh = (row for batch in results for row in batch)
            for ws in work:
                for addr in ws.starts:
                    entry = hits.pop(addr, None)
                    if entry is None:
                        entry = next(fresh)
                        if cache:
                            mapped, meta = missing[addr]
                            data = json.dumps(entry, separators=(",", ":")).encode()
                            db.execute("INSERT OR REPLACE INTO lifts VALUES(?,?,?,?,?)",
                                       (mapped, addr, meta, sha256(data).digest(), data))
                    if not entry[0]:
                        refused[f"{addr:08x}"] = entry[1]
                        continue
                    source, setter, leaf, rows, fused, exits = entry
                    if setter:
                        writer.setters[addr] = setter
                    steps = [unpack(row) for row in rows]
                    program.inspect(addr, steps, source, writer.saves, lambda *_: leaf)
                    program.functions[addr], program.fused[addr] = steps, fused
                    program.uses[addr], program.exits[addr] = 0, exits
                    bodies[addr] = source
            db.commit()
    writer.solve(b"".join(ws.buf for ws in work))
    return bodies, refused


class Fragments(Writer):
    """Collect one batch. Only the parent decides shard boundaries."""
    def __init__(self, program, saves, protected):
        self.program, self.saves, self.protected = program, saves, protected
        self.setters, self.guarded = program.checked, set()
        self.fragments = []
        self.fast = self.pending = self.adapters = None

    def append(self, kind, queue, lines):
        self.fragments.append((kind, compact(lines) if kind in ("fast", "slow") else lines))


def render(batch):
    program, saves, protected, group = batch
    writer = Fragments(program, saves, protected)
    for args in group:
        writer.add(*args)
    return writer.fragments, writer.guarded, program.cacheable


def subset(program, group):
    # Transfer solved facts only for this batch and its direct callees.
    p = Program()
    p.any_exit = program.any_exit
    for addr, _, _ in group:
        steps = p.functions[addr] = program.functions[addr]
        p.exits[addr] = program.exits[addr]
        for step in steps:
            if step in program.dead_fsw:
                p.dead_fsw[step] = program.dead_fsw[step]
            if step.target in program.functions:
                p.functions.setdefault(step.target, None)
    p.checked = program.checked & p.functions.keys()
    p.opaque = program.opaque & p.functions.keys()
    for addr in p.functions:
        p.gpr_in[addr], p.gpr_mod[addr] = program.gpr_in[addr], program.gpr_mod[addr]
        p.segments[addr] = program.segments[addr]
        if addr in program.leaves:
            p.leaves[addr] = program.leaves[addr]
    return p


def emit(work, writer, bodies, jobs):
    def groups():
        group = []
        for ws in work:
            for addr in ws.starts:
                if addr in bodies:
                    instructions = {s.addr: ws.buf[s.addr-ws.base:s.addr-ws.base+s.size]
                                    for s in writer.program.functions[addr] if s.addr is not None}
                    group.append((addr, bodies.pop(addr), instructions))
                    if len(group) >= 64:
                        yield group
                        group = []
        if group:
            yield group

    if jobs == 1:
        for group in groups():
            for args in group:
                writer.add(*args)
        return
    queues = {"fast": writer.fast, "slow": writer.pending, "adapters": writer.adapters}
    with pool(jobs) as workers:
        batches = ((subset(writer.program, group), writer.saves, writer.protected, group) for group in groups())
        for fragments, guarded, cacheable in ordered(workers, jobs, render, batches):
            writer.guarded.update(guarded)
            writer.program.cacheable.update(cacheable)
            for kind, lines in fragments:
                writer.enqueue(kind, queues[kind], lines)
