"""Synthetic forced levels, recorded step handoff and paired helper exports."""
from contextlib import ExitStack
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import wave

from PIL import Image

from tools.qa import level_sweep as sweep, run_4stage as four, sweep_play as play

ROOT = Path(__file__).resolve().parents[1]


def tape(end):
    return struct.pack('<8s7I', b'PORTREC1', 0, 0, 0, 0, 0, 0, end)


def sound(path, count):
    with wave.open(str(path), 'wb') as wav:
        wav.setparams((2, 2, 48000, 0, 'NONE', ''))
        wav.writeframes(b'\x00\x10\x00\x10' * count)


def boot(runner, name, **opts):
    folder = runner.out / name
    (folder / 'shots').mkdir(parents=True)
    (folder / 'scene').mkdir()
    words = runner.command(folder, **opts)
    assert '--scene-dump-at' in words and '--qa-ram' in words
    (folder / 'scene/start.ptrec').write_bytes(tape(60))
    shade = int((runner.out / 'ram.txt').read_text().strip()) * 60
    image = Image.new('RGB', (64, 40), (shade, shade, shade))
    image.paste('white', (0, 0, 32, 40))
    for i in range(runner.first, runner.first + 12):
        image.save(folder / f'shots/frame_{i}.png')
    sound(folder / 'mix.wav', 15000)


class Stepped(play.coop.StepGame):
    def start(self):
        assert '--qa-ram' in self.args and '--step-ipc' in self.args
        assert self.args[self.args.index('--replay-until') + 1] == '60'
        assert Path(self.args[self.args.index('--replay') + 1]).is_file()

    def advance(self, frames):
        self.vblank += frames

    def pads(self, *pads):
        self.held = pads

    def rgb(self):
        image = Image.new('RGB', (320, 240), (60, 30, 60))
        image.paste('white' if self.vblank // 30 % 2 else 'black', (0, 40, 160, 180))
        return image

    def emit(self, stem):
        path = stem.with_suffix('.ptrec')
        path.write_bytes(tape(self.vblank))
        return path


def ask(session, body, parse, *args, **kwargs):
    assert body['model'] == 'fixture' and 'folded-mesh' in body['grammar']
    tag = 'glare' if body['seed'] == 44 else 'none'
    text = json.dumps(dict(s='play', p1='RIGHT A B', anomaly=tag))
    return parse(dict(choices=[dict(message=dict(content=text))])), {}


def export(args, name, words):
    def value(key):
        return words[words.index(key) + 1]
    assert value('--qa-pass-dump-frame') == '1'
    helper = name == 'helper'
    root = Path(value('--qa-export-dir' if helper else '--qa-export'))
    if helper:
        assert '--qa-start-paused' in words and value('--qa-step-frames') == '1'
        assert value('--qa-load-snapshot').is_file() and value('--qa-input').is_file()
    else:
        assert '--qa-ram' in words and value('--replay').is_file()
        assert value('--qa-dump-snapshot') == f'{args.vblank}:{args.out / "scene.qasnap"}'
        (args.out / 'scene.qasnap').write_bytes(b'snapshot')
        value('--log').write_text('EXIT: ok')
        sound(value('--audio-dump'), 16000)
    (root / 'frames').mkdir(parents=True)
    (root / 'meta.json').write_text(json.dumps(dict(schema='phangrade.emu_export.v1', complete=True,
        dropped_events=0, vblanks_simulated=1, vblanks_captured=[1], snapshot_base_vblank=args.vblank)))
    (root / 'draws.jsonl').write_text(json.dumps(dict(vblank=1, n=1, k='draw', target=dict(w=100, h=100),
                                                       bbox_px=[0, 0, 90, 90])))
    sound(root / 'audio.wav', 800)
    passes = root / 'passes/frame_000001'
    passes.mkdir(parents=True)
    roles = ('opaque', 'translucent', 'modvol')
    (passes / 'passes.json').write_text(json.dumps(dict(passes=[dict(kind=k) for k in roles])))
    changed = helper and args.vblank == 209 and args.out.parent.name.startswith('level1-')
    for i, delta in enumerate((9, 8, 18)):
        image = Image.new('RGB', (8, 6), (delta if changed else 0, 0, 0))
        image.save(passes / f'pass_{i:02}.png')
    image.save(root / 'frames/frame_000001.png')


class Coverage(unittest.TestCase):
    def test_help(self):
        for tool in ('level_sweep', 'run_4stage'):
            cmd = [sys.executable, ROOT / f'tools/qa/{tool}.py', '--help']
            help_text = subprocess.check_output(cmd, text=True)
            for word in ('--coverage', '--vlm-play', '--vlm-decisions', '--vlm-url', '--vlm-model',
                         '--vlm-preset', '--qasnap-compare', '--emu-helper'):
                self.assertIn(word, help_text)

    def test_selection(self):
        levels = [dict(id=str(i), chapter=i // 10) for i in range(120)]
        select = sweep.sweep_options.select
        self.assertEqual(select(levels, None, None), levels)
        self.assertEqual(select(levels, 'complete', None), levels)
        self.assertEqual(select(levels, 'smoke', None), levels[:1])
        samples = select(levels, 'standard', None)
        self.assertEqual({s['chapter'] for s in samples}, set(range(12)))
        self.assertLess(len(samples), len(levels))
        missions = [dict(id=f'mission_{i // 4}_part{i}') for i in range(24)]
        self.assertEqual(len({m['id'].split('_')[1] for m in select(missions, 'standard', None)}), 6)
        with self.assertRaises(SystemExit):
            sweep.main(['fake', '--coverage', 'complete', '--only', 'one'])

    def test_default_dispatch(self):
        with patch.object(four, 'choose', return_value=[self.entry]), \
                patch.object(four.qa_incremental, 'commits', return_value={'fake': 'abc'}), \
                patch.object(four.qa_incremental, 'status', return_value=('STALE', 'new', None, None)), \
                patch.object(four.Stage, 'step') as step:
            self.assertEqual(four.main(['--game', 'fake', '--stages', '2', '--dry-run']), 0)
        self.assertEqual(step.call_args.args[2][:-2], ['fake', '--save-checkpoints', '--ref-compare', 'all',
                                                     '--triage-on-flag', 'passes,rdc'])
        self.assertEqual(step.call_args.args[3], 4 * 3600)

    def setUp(self):
        stack = self.stack = ExitStack()
        self.addCleanup(stack.close)
        root = self.root = Path(stack.enter_context(tempfile.TemporaryDirectory()))
        stack.enter_context(patch.dict(os.environ))
        scene = root / 'tests/qa_scenes/fake.json'
        scene.parent.mkdir(parents=True)
        game = dict(game='fake', console='dreamcast', scenes=[dict(id='field', frame=60)], exe=sys.executable)
        scene.write_text(json.dumps(game))
        self.entry = dict(scene=scene, slug='fake', key='fake', guide=None, exe=Path(sys.executable),
                          source=root / 'fake.disc', console='dreamcast', target='dreamcast_sh4')
        self.levels = root / '.work/level_sweep'
        self.levels.mkdir(parents=True)
        levels = [sweep.level_finder.level(i, f'level{i}', ram=[str(i)]) for i in (1, 2)]
        self.manifest = self.levels / 'fake_levels.json'
        self.manifest.write_text(json.dumps(dict(game='fake', levels=levels, status='ready', census_levels=2,
                                                 base_scene='field', capture_frame=60, mode='ram')))
        for module in (four, sweep):
            stack.enter_context(patch.object(module, 'ROOT', root))
        stack.enter_context(patch.object(sweep.level_finder, 'WORK', self.levels))
        stack.enter_context(patch.object(sweep.qa_sweep.Runner, 'run', boot))
        stack.enter_context(patch.object(play.coop, 'StepGame', Stepped))
        stack.enter_context(patch.object(play.VlmEndpointPool, 'check', return_value=['fake']))
        stack.enter_context(patch.object(play.VlmEndpointPool, 'ask', side_effect=ask))
        stack.enter_context(patch.object(play.lockstep, 'snapshot_info', return_value=(0, tape(1))))
        self.commands = stack.enter_context(patch.object(play.lockstep, 'command', side_effect=export))

    def test_complete(self):
        def step(stage, name, script, words, timeout):
            self.assertEqual(name, 'level_sweep')
            return sweep.main(list(map(str, words)))
        with patch.object(four, 'choose', return_value=[self.entry]), \
                patch.object(four.qa_incremental, 'commits', return_value={'fake': 'abc'}), \
                patch.object(four.qa_incremental, 'record') as stamp, \
                patch.object(four.qa_incremental, 'status') as fresh, patch.object(four.Stage, 'step', step):
            code = four.main(['--game', 'fake', '--stages', '2', '--coverage', 'complete', '--vlm-play',
                              '--vlm-decisions', '5', '--vlm-url', 'http://localhost', '--vlm-model', 'fixture',
                              '--qasnap-compare', '--emu-helper', 'helper.exe', '--out', str(self.root / 'qa')])
        self.assertEqual(code, 1)  # injected pass mismatch
        stamp.assert_not_called()
        fresh.assert_not_called()
        out = self.root / 'qa/fake/stage2/sweep'
        doc = json.loads((out / 'summary.json').read_text())
        self.assertEqual(doc['visited'], 2)
        self.assertEqual(self.commands.call_count, 8)
        first, second = doc['levels']
        self.assertEqual([first['status'], second['status']], ['FAIL', 'WARN'])
        for row in doc['levels']:
            self.assertEqual(row['vlm_findings'], [dict(vblank=210, tag='glare')])
            self.assertEqual([p['reasons'] for p in row['checkpoints']], [['glare'], ['periodic']])
            self.assertEqual(row['rig'], 'PASS')
            self.assertEqual(row['audio_log'], 'PASS')
            self.assertEqual(len(row['decisions']), 5)
            self.assertTrue((out / row['recording']).is_file())
        self.assertEqual(first['pass_metrics']['pixels_gt8'], 48)
        self.assertEqual(first['pass_metrics']['mae'], 6)
        self.assertLess(first['frame_metrics']['ssim'], 1)
        self.assertEqual(first['checkpoints'][0]['passes'][1]['pixels_gt8'], 0)
        self.assertEqual(second['pass_metrics']['mae'], 0)
        report = (out / 'COMPLETE_COVERAGE_REPORT.md').read_text(encoding='utf-8')
        for word in ('level1', 'level2', 'glare', 'diff_passes.json', 'SSIM'):
            self.assertIn(word, report)
        with Image.open(out / 'collage.png') as sheet:
            self.assertEqual(sheet.size, (1120, 492))
            self.assertNotEqual(sheet.getpixel((700, 120)), (0, 0, 0))
            self.assertNotEqual(sheet.getpixel((980, 120)), (0, 0, 0))

    def test_native_only(self):
        code = sweep.main(['fake', '--coverage', 'smoke', '--vlm-play', '--vlm-url', 'http://localhost',
                           '--vlm-model', 'fixture', '--vlm-decisions', '1'])
        self.assertEqual(code, 0)
        self.assertEqual(self.commands.call_count, 1)
        self.assertEqual(self.commands.call_args.args[1], 'native')

    def test_local_model_and_incomplete_census(self):
        data = json.loads(self.manifest.read_text())
        self.manifest.write_text(json.dumps(dict(data, census_levels=3)))
        os.environ.update(LLAMA_SERVER=sys.executable, VLM_MMPROJ=str(self.manifest))
        with patch.object(four.vlm_server, 'Server') as server, \
                patch.object(play.VlmEndpointPool, 'ask', side_effect=lambda session, body, *a, **kw:
                             ask(session, dict(body, model='fixture'), *a, **kw)):
            code = sweep.main(['fake', '--coverage', 'complete', '--vlm-play', '--vlm-decisions', '1',
                               '--vlm-preset', 'interactive', '--vlm-model', str(self.manifest)])
        self.assertEqual(code, 1)
        server.assert_called_once()
        self.assertEqual(server.call_args.args[0].model, str(self.manifest))
        self.assertEqual(server.call_args.args[0].parallel, 1)
        server.return_value.__enter__.return_value.__exit__.assert_called_once()
        doc = json.loads((self.levels / 'fake/sweep/summary.json').read_text())
        self.assertEqual([row['status'] for row in doc['levels']], ['PASS', 'PASS'])
        self.assertTrue(doc['incomplete'])
        self.assertEqual(doc['status'], 'FAIL')

    def test_missing_helper_export(self):
        def fail_helper(args, name, words):
            if name == 'helper':
                raise ValueError('helper offline')
            export(args, name, words)
        self.commands.side_effect = fail_helper
        code = sweep.main(['fake', '--coverage', 'complete', '--qasnap-compare', '--emu-helper', 'bad.exe'])
        self.assertEqual(code, 1)
        doc = json.loads((self.levels / 'fake/sweep/summary.json').read_text())
        self.assertEqual(len(doc['levels']), 2)
        for row in doc['levels']:
            self.assertIn('helper offline', row['checkpoints'][0]['errors'])
            self.assertEqual(row['rig'], 'PASS')
            self.assertEqual(row['audio_log'], 'PASS')


if __name__ == '__main__':
    unittest.main()
