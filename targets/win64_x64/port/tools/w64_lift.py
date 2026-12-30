"""Batch x64 lifting with bounded submission and ordered commit.
Nearest existing: w64_compile.py - schedules independent C files, not dispatch entries.
"""
from bisect import bisect_right
from collections import Counter, deque
from contextlib import closing
from hashlib import sha256
import json
import os
import re
import sqlite3

from x64.interproc import local, solve, ALL
from x64.lift import Refusal, verified_leaf
from w64_cache import bodies, decode, lookup, store
from w64_parts import chunks


class Permissions:
    def __init__(self, modules, start):
        self.start = start
        self.spans = sorted((p.base+s.start,p.base+s.end,s.flags)
                            for p in modules.values() for s in p.sections)
        self.keys = [lo for lo,_,_ in self.spans]

    def __call__(self, va, n, write):
        j = bisect_right(self.keys,va)-1
        if j >= 0 and va+n <= self.spans[j][1] and self.spans[j][2] & (0x80000000 if write else 0x40000000):
            return va-self.start


def analysis(db, original, calls, static, fh4, lifted):
    selection = os.getenv('W64_VERIFY_LEAVES','auto').strip()
    requested = set() if selection in ('auto','off') else {int(x,16) for x in selection.split(',') if x}
    optimize = static is not None and os.getenv('W64_CALLS','on')!='off'
    graph, leaves = {}, {}
    if fh4 or selection!='off' or optimize:
        for pc, data in db.execute('SELECT pc,body FROM walk WHERE candidate=1 ORDER BY rowid'):
            if pc not in original:
                continue
            f = decode(data)
            graph[pc] = local(f)
            if pc in calls and (selection=='auto' or pc in requested):
                # verified_leaf itself emits C. Keep its standalone result
                # distinct from the restartable part for this same address.
                key = pc, sha256(b'leaf\0'+data).digest()
                saved = lookup(lifted, key)
                if saved is None:
                    saved = [verified_leaf(f)]
                    store(lifted, key, saved)
                if saved[0]:
                    leaves[pc] = saved[0]
    effects = {a:v for a,v in solve(graph).items() if v!=ALL} if optimize else None
    return graph, (leaves, static, effects)


def lift(batch, options):
    results = []
    for raw in batch:
        f = decode(raw)
        counts, parts = Counter(), []
        for entries, lines in chunks(f, *options, traffic=counts):
            found = {int(pc,16) for line in lines for pc in re.findall(r'\bto=T_([0-9a-f]+);',line)}
            parts.append((entries, lines, sorted(found)))
        results.append((f.evidence, counts, parts))
    return results


def ordered(rows, options, db, pool, jobs):
    leaves, static, effects = options
    context = sha256(repr((leaves, vars(static) if static else None, effects)).encode())
    pending = deque()

    def submit(batch):
        missing = [raw for _, raw, result in batch if raw is not None and result is None]
        future = pool.submit(lift, missing, options) if pool and missing else None
        pending.append((batch, missing, future))

    def finish():
        batch, missing, future = pending.popleft()
        fresh = iter(future.result() if future else lift(missing, options))
        for key, raw, result in batch:
            if raw is not None and result is None:
                result = next(fresh)
                store(db, key, result)
            yield key[0], result

    batch, size = [], 0
    for pc, raw in rows:
        h = context.copy()
        if raw:
            h.update(raw)
            size += len(raw)
        key = pc, h.digest()
        batch.append((key, raw, lookup(db,key) if raw else None))
        if size >= 96000 or len(batch)>=64:
            submit(batch)
            batch, size = [], 0
            if len(pending)>=2*jobs:
                yield from finish()
    if batch:
        submit(batch)
    while pending:
        yield from finish()


def translate_module(pe, pending, core, cache, pool, jobs, static, emit):
    path, future = pending
    if future:
        future.result()
    with closing(sqlite3.connect(path)) as db, bodies(cache, core, pe) as lifted:
        stats, required, original, calls = json.loads(db.execute('SELECT data FROM summary').fetchone()[0])
        graph, options = analysis(db, set(original), set(calls), static, pe.fh4, lifted)
        rows = db.execute('SELECT pc,body FROM walk ORDER BY rowid')
        try:
            for pc, result in ordered(rows, options, lifted, pool, jobs):
                emit(pc, result)
        except Refusal:
            # Commit only previously completed batches for the next pass.
            if lifted is not None:
                lifted.commit()
            raise
        return stats, required, graph
