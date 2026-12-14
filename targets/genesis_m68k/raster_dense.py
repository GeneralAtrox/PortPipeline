"""Stride-one comparison of cached Genesis scanouts, with no frame search.

Nearest existing: build.py compares periodic snapshots to the interpreter.
Run with a capture directory containing clip/{ph,gx,bl,base}/{done,log,raw,pad}.
'done' is JSON with sha (ROM), zone, n (ticks), start (first raw tick, zero-based).
'log' begins each line with tick, width, height and libretro pixel format.
'raw' holds tightly packed frames from start through n-1. base is a previous
build and can only detect regressions. Only GX and BlastEm supply expected pixels.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import time

import numpy as np

CLIPS = ('Hydrocity 2', 'Competition', 'Angel Island 2', 'Mega-Lo-Mania',
         'Batman & Robin', 'OutRun', 'Castlevania', 'Gunstar Heroes')


def lut(levels):
    return np.abs(np.arange(256)[:, None]-levels).argmin(axis=1).astype('u2')


TABLES = {'ph': lut(np.arange(15)*18), 'gx': lut(np.arange(15)*17),
          'bl': lut(np.array([0, 27, 49, 71, 87, 103, 119, 130, 146, 157, 174, 190, 206, 228, 255]))}
TABLES['base'] = TABLES['ph']


def palette(engine, fmt):
    tab = TABLES[engine]
    if fmt == 1:
        # Encode four bits per component. Alpha is not part of the scanout.
        return (tab[np.arange(65536) & 255] | (tab[np.arange(65536) >> 8] << 4), tab << 8)
    if fmt != 2:
        raise ValueError(f'unsupported pixel format {fmt}')
    x = np.arange(65536)
    return tab[(x & 31)*255//31] | (tab[(x >> 5 & 63)*255//63] << 4) | (tab[(x >> 11)*255//31] << 8)


def read(root, engine, count):
    d = root/engine
    meta = json.loads((d/'done').read_text())
    start, n = meta['start'], meta['n']
    rows = (d/'log').read_text().splitlines()
    if len(rows) != n or not 0 <= start <= n-count:
        raise ValueError(f'{d} missing frames')
    offset = 0
    out = []
    table = {}
    data = np.memmap(d/'raw', dtype='u1', mode='r')
    for i in range(start, n):
        row = list(map(int, rows[i].split()))
        tick, w, h, fmt = row[:4]
        if tick != i or h not in (224, 240, 448) or w not in (256, 320):
            raise ValueError(f'{d} bad scanout at {i}')
        if engine in ('bl', 'gx') and row[-1] != 1:
            raise ValueError(f'{d} expected one callback at {i}')
        if fmt not in table:
            table[fmt] = palette(engine, fmt)
        raw = np.frombuffer(data, '<u4' if fmt == 1 else '<u2', w*h, offset).reshape(h, w)
        offset += raw.nbytes
        if i < n-count:
            continue
        if h == 240:
            raw = raw[8:232]
        if fmt == 1:
            lo, hi = table[fmt]
            out.append(lo[raw & 65535] | hi[(raw >> 16) & 255])
        else:
            out.append(table[fmt][raw])
    if offset != len(data) or (d/'pad').stat().st_size != n:
        raise ValueError(f'{d} unexpected capture length')
    return (meta['sha'], meta['zone'], n, (d/'pad').read_bytes()), out


def measure(root, name, count=150):
    diagnostic = name == 'interlace'
    captures = [read(root/name, e, count) for e in (['ph', 'gx', 'bl'] if diagnostic
                                                  else ['ph', 'gx', 'bl', 'base'])]
    identity, candidate = captures[0]
    if any(meta != identity for meta, _ in captures):
        raise ValueError(f'{name} capture inputs differ')
    lost, gained, errors, votes, exact, changed = [], [], [], [], 0, 0
    for i, frames in enumerate(zip(*(images for _, images in captures), strict=True)):
        ph, gx, bl = frames[:3]
        tick = identity[2]-count+i+1
        if any(x.shape != ph.shape for x in frames):
            raise ValueError(f'{name} inconsistent geometry at {tick}')
        if diagnostic and ph.shape != (448, 320):
            raise ValueError('Mode 2 must be 320x448')
        agree = gx == bl
        votes.append(float(agree.mean()))
        bad = (ph != gx) & agree
        errors.append(float(bad.sum()/agree.sum()) if agree.any() else 1.)
        if not diagnostic:
            old = frames[3]
            old_bad = (old != gx) & agree
            # Track every newly bad pixel, including isolated CRAM dots.
            changed += int(np.count_nonzero(bad & ~old_bad))
            if agree.all() and not old_bad.any() and bad.any():
                lost.append(tick)
            if agree.all() and old_bad.any() and not bad.any():
                gained.append(tick)
        exact += int(agree.all() and not bad.any())
    static = all(np.array_equal(x, candidate[0]) for x in candidate[1:])
    good = sum(e <= .0025 for e in errors)
    result = dict(name=name, first_tick=identity[2]-count+1,
                  frames=count, within_limit=good, p95=float(np.percentile(errors, 95)),
                  mean_consensus=float(np.mean(votes)), exact=exact, lost=lost, gained=gained,
                  newly_wrong_pixels=changed, static=static, errors=errors, coverage=votes)
    result['passed'] = not (lost or changed or static) and good >= .95*count
    if diagnostic:
        result['gx_full_errors'] = [int((p != g).sum()) for p, g, _ in zip(*(v for _, v in captures))]
        result['bl_full_errors'] = [int((p != b).sum()) for p, _, b in zip(*(v for _, v in captures))]
        # BlastEm 1.0.1-pre presents an 11-row border on this NTSC chart.
        # Report overlap separately. Never subtract it from the verdict.
        result['bl_overlap_errors'] = [int((p[:-11] != b[11:]).sum())
                                       for p, _, b in zip(*(v for _, v in captures))]
        # The diagnostic is a stationary tile chart. Require real detail in
        # alternating lines and full equality to both cores, not just sparse consensus.
        result['passed'] = bool(not any(result['gx_full_errors']) and
                                not any(result['bl_full_errors']) and
                                all(np.any(x[::2] != x[1::2]) for x in candidate))
    return result


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('root', type=Path)
    ap.add_argument('--report', type=Path)
    args = ap.parse_args()
    start = time.perf_counter()
    with ThreadPoolExecutor(4) as pool:
        results = list(pool.map(lambda name: measure(args.root, name), CLIPS))
    results.append(measure(args.root, 'interlace', 4))
    for r in results:
        print(r['name'], r['within_limit'], '/', r['frames'], f"p95={r['p95']:.6%}",
              f"consensus={r['mean_consensus']:.3%}", 'exact', r['exact'], 'lost', len(r['lost']),
              'new errors', r['newly_wrong_pixels'], 'static', r['static'], 'pass', r['passed'])
    print(f'{time.perf_counter()-start:.3f}s')
    if args.report:
        args.report.write_text(json.dumps(results, indent=2)+'\n')
    raise SystemExit(not all(r['passed'] for r in results))
