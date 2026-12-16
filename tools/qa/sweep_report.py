"""Unify level results and lockstep bundles into a coverage table and a four-column contact sheet.

Nearest existing: level_collage.py shows native levels and reference strips without pass heatmaps or gate verdicts.
"""
import json

import numpy as np
from PIL import Image, ImageDraw, ImageOps

from tools.qa import emu_parity_diff as parity, emu_pass_diff as passes
from tools.qa import sweep_options
from port.tools import gfx_oracle


def worst(metrics):
    scores = [m for m in metrics if 'mae' in m]
    if not scores:
        return {}
    return dict(mae=max(m['mae'] for m in scores), ssim=min(m['ssim'] for m in scores),
                pixels_gt8=max(m['pixels_gt8'] for m in scores))


def measure(folder, point):
    """Consume the runner's --mode passes output, including mismatches and missing passes."""
    report = json.loads((folder / 'diff_passes.json').read_text(encoding='utf-8'))
    point['passes'] = report['passes']
    point['pass_metrics'] = worst(point['passes'])
    ref, port = (parity.frames(folder / side)[1] for side in ('emu', 'port'))
    metrics = passes.image_metrics(ref, port, parity.pixels)
    point['frame_metrics'] = metrics
    if 'mae' not in metrics:
        point['errors'].append('different frame dimensions')


def aggregate(row):
    points = row['checkpoints']
    for name in ('frame_metrics', 'pass_metrics'):
        row[name] = worst(point.get(name, {}) for point in points)
    for name in ('rig', 'audio_log'):
        row[name] = max((point[name] for point in points), key=('PASS', 'WARN', 'INCOMPLETE', 'FAIL').index)


def heatmaps(folder, point):
    """Maximum channel error at each pixel across all paired lists of the indicated role."""
    ref, port = (passes.inventory(folder / side)[1] for side in ('emu', 'port'))
    maps = {}
    for item in point['passes']:
        role = item['role']
        if role not in ('opaque', 'translucent', 'modvol') or 'mae' not in item:
            continue
        a, b = ref[item['reference']['index']]['png'], port[item['native']['index']]['png']
        with Image.open(a) as left, Image.open(b) as right:
            delta = passes.rgb_delta(np.asarray(left.convert('RGB')), np.asarray(right.convert('RGB')))
        col = 2 if role == 'opaque' else 3
        error = delta.max(axis=2)
        if col in maps:
            if maps[col].shape != error.shape:
                raise ValueError('different pass sizes')
            error = np.maximum(maps[col], error)
        maps[col] = error
    return {col: gfx_oracle.heatmap(data) for col, data in maps.items()}


def panels(out, row):
    images = {}
    if row.get('picture'):
        with Image.open(out / row['picture']) as image:
            images[0] = image.convert('RGB')
    points = row.get('checkpoints', [])
    if not points:
        return images, ''
    point = max(points, key=lambda p: (p.get('pass_metrics', {}).get('mae', -1),
                                       p.get('frame_metrics', {}).get('mae', -1)))
    folder = out / point['folder']
    label = f"v{point['vblank']}"
    for col, side in enumerate(('port', 'emu')):
        try:
            with Image.open(parity.frames(folder / side)[1]) as image:
                images[col] = image.convert('RGB')
        except (OSError, ValueError, KeyError):
            if col == 0 and row.get('picture'):
                label += ' (boot image)'
    if point.get('passes'):
        try:
            images.update(heatmaps(folder, point))
        except (OSError, KeyError, ValueError) as error:
            label += f' (heatmaps unavailable: {error})'
    return images, label


def collage(args, rows):
    w, h, label = 280, 210, 24
    sheet = Image.new('RGB', (4*w, label + len(rows)*(h+label)), (18, 20, 28))
    draw = ImageDraw.Draw(sheet)
    helper = args.emu_helper.stem if args.qasnap_compare else 'EmuHelpers'
    for i, title in enumerate(('Port', helper, 'Opaque diff', 'Translucent / Modvol diff')):
        draw.text((i*w+6, 6), title, fill='white')
    for i, row in enumerate(rows):
        y = label + i*(h+label)
        images, detail = panels(args.out, row)
        text = f"{row['id']}   {row['status']}   {detail}   Rig {row.get('rig', '-')}   Audio/log {row.get('audio_log', '-')}"
        if metrics := row.get('pass_metrics'):
            text += f"   Pass MAE {metrics['mae']:.3f}   SSIM {metrics['ssim']:.5f}   Pixels > 8 {metrics['pixels_gt8']}"
        if row.get('vlm_findings'):
            text += '   VLM ' + ', '.join(dict.fromkeys(f['tag'] for f in row['vlm_findings']))
        draw.text((6, y+5), text, fill={'PASS': 'lightgreen', 'WARN': 'gold', 'FAIL': 'salmon'}[row['status']])
        for col in range(4):
            if col in images:
                tile = ImageOps.contain(images[col], (w-2, h))
                sheet.paste(tile, (col*w+(w-tile.width)//2, y+label+(h-tile.height)//2))
            else:
                draw.text((col*w+8, y+label+h//2), 'Unavailable', fill='gray')
    sheet.save(args.out / 'collage.png')


def score(metrics):
    if not metrics:
        return '- | - | -'
    return f"{metrics['mae']:.3f} | {metrics['ssim']:.5f} | {metrics['pixels_gt8']}"


def write(args, manifest, rows):
    count, census = len(manifest['levels']), manifest.get('census_levels')
    incomplete = sweep_options.incomplete(args, manifest, rows)
    status = 'FAIL' if incomplete else max((r['status'] for r in rows), key=('PASS', 'WARN', 'FAIL').index)
    doc = dict(game=manifest['game'], coverage=args.coverage or 'legacy', status=status, discovered=count,
               census_levels=census, incomplete=incomplete, visited=len(rows), levels=rows)
    (args.out / 'summary.json').write_text(json.dumps(doc, indent=1), encoding='utf-8')
    lines = [f"# Coverage for {manifest['game']} — {status}", '',
             f"{len(rows)} of {count} manifest levels attempted. Census count {census if census is not None else 'unknown'}.",
             '', 'Scores show maximum RGB MAE, minimum luma SSIM and maximum pixel count with any channel delta over 8.',
             'The collage shows the checkpoint with the highest pass MAE for each level. A dash means unavailable.', '',
             '![Pass comparisons](collage.png)', '']
    if incomplete:
        lines += ['**Incomplete coverage. The forcing manifest does not cover the full census.**', '']
    lines += ['| Level | Result | Frame MAE | SSIM | Pixels > Δ8 | Pass MAE | SSIM | Pixels > Δ8 | Rig | Audio/log | VLM |',
              '|---|---|---:|---:|---:|---:|---:|---:|---|---|---|']
    for row in rows:
        tags = ', '.join(f"{f['tag']} @ {f['vblank']}" for f in row.get('vlm_findings', []))
        lines.append(f"| {row['id']} | {row['status']} | {score(row.get('frame_metrics'))} | "
                     f"{score(row.get('pass_metrics'))} | {row.get('rig', '-')} | {row.get('audio_log', '-')} | "
                     f"{tags or ('none' if row.get('decisions') else '-')} |")
    for row in rows:
        lines += ['', f"## {row['id']}", '']
        if row.get('recording'):
            lines.append(f"[Recording]({row['recording']})")
        if row['issues'] or row.get('error'):
            lines.append(' '.join([*row['issues'], row.get('error', '')]))
        for point in row.get('checkpoints', []):
            folder = point['folder']
            links = f"[v{point['vblank']}]({folder}/summary.md)"
            if (args.out / folder / 'scene.qasnap').is_file():
                links += f' [snapshot]({folder}/scene.qasnap)'
            if point.get('passes'):
                links += f' [passes]({folder}/diff_passes.json)'
            lines.append(f"- {links} ({', '.join(point['reasons'])}) {point['status']}, rig {point['rig']}, "
                         f"audio/log {point['audio_log']} {' '.join(point['errors'])}".rstrip())
    (args.out / 'COMPLETE_COVERAGE_REPORT.md').write_text('\n'.join(lines)+'\n', encoding='utf-8')
    collage(args, rows)
