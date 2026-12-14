"""Gate cached, tick-matched WAV triples from Mega Drive captures.

Nearest existing: gate_live_av.py measures device playback, not reference PCM.
Each clip directory holds ph.wav, bl.wav and gx.wav. Use the source rate
for each core. The manifest supplies the number of ticks and E/U/J region.
"""
import os
import sys
from pathlib import Path

if __name__ == '__main__':
    os.environ['OPENBLAS_NUM_THREADS'] = '1'
    os.environ['MKL_NUM_THREADS'] = '1'

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'port/tools'))
from audio_oracle import compare

REQUIRED = {'usa-boot', 'europe-boot', 'data-select', 'angel-island', 'hydrocity',
            'competition', 'rage2', 'thunder-force4', 'gunstar', 'comix-zone',
            'shinobi3', 'earthworm-jim'}


def run(root, workers=8):
    clips = json.loads((root/'clips.json').read_text(encoding='utf8'))
    if missing := REQUIRED - clips.keys():
        raise ValueError(f'missing clips {sorted(missing)}')

    def score(item):
        name, engine = item
        zone, frames = clips[name]['zone'], clips[name]['frames']
        if zone not in ('E', 'U', 'J') or not 300 <= frames <= 900:
            raise ValueError(f'invalid clip {name}')
        hz, lines = (53203424, 313) if zone == 'E' else (53693175, 262)
        return dict(name=name, reference=engine, **compare(root/name/'ph.wav',
                    root/name/(engine+'.wav'), hz, frames, lines*3420))

    with ThreadPoolExecutor(workers) as pool:
        return list(pool.map(score, [(n, e) for n in clips for e in ('gx', 'bl')]))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    parser.add_argument('--workers', type=int, default=8)
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    start = time.perf_counter()
    scores = run(args.root, args.workers)
    if args.report:
        args.report.write_text(json.dumps(scores, indent=2, allow_nan=False)+'\n')
    for r in scores:
        print(r['name'], r['reference'], r['samples']-r['expected'],
              f"{r['median']:.5f} {r['p05']:.5f} {r['rms_db']:+.3f} "
              f"{max(map(abs, r['band_db'])):.3f} {r['onset_r']:.5f}",
              r['pitch_cents'], r['unmatched_clicks'], ','.join(r['failed']) or 'PASS')
    passed = sum(not r['failed'] for r in scores)
    print(f'{passed}/{len(scores)} comparisons passed in {time.perf_counter()-start:.3f}s')
    raise SystemExit(passed != len(scores))
