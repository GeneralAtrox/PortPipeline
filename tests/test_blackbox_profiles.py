"""Exercise profile resolution, launch, transport and shared QA evidence without running a game.
Nearest existing: tests/test_qa_sweep_plants.py - checks the native sweep, not profile-driven jobs.
"""
from contextlib import chdir
import json
import struct
import subprocess
from types import SimpleNamespace
from unittest.mock import Mock, patch

from PIL import Image
import sys
from pathlib import Path
import unittest
import tempfile

BLACKBOX_DIR = Path(__file__).resolve().parents[1] / 'tools' / 'blackbox'
if str(BLACKBOX_DIR) not in sys.path:
    sys.path.insert(0, str(BLACKBOX_DIR))

import blackbox_profiles as bp
import blackbox_session as bs
from cycle_guard import CycleGuard
import blackbox_run as runner
import blackbox_step as step
import blackbox_vlm as vlm

ROOT = BLACKBOX_DIR.parents[1]


class BlackboxProfilesTest(unittest.TestCase):
    def test_default_console_preserves_n64_compat(self):
        raw = {
            'schema': 'phangrade.qa_route.v1',
            'game': 'smash',
            'title': 'supersmashbros',
            'controls': {
                'buttons': ['START', 'A', 'B', 'UP', 'DOWN', 'LEFT', 'RIGHT', 'WAIT'],
                'prompts': ['A confirms, B backs out.'],
            },
            'steps': [{'id': 'entry', 'goal': 'Start'}, {'id': 'play', 'goal': 'Fight'}],
        }
        route = bp.resolve_route(raw)
        self.assertEqual(route['console'], 'n64')
        self.assertEqual(route['_profile']['frame_size'], (320, 240))
        self.assertEqual(route['_profile']['play_button'], (0.88, 0.93))
        self.assertEqual(route['_profile']['keys']['A'], ord('X'))
        self.assertEqual(route['_profile']['keys']['START'], 13)
        self.assertIn('Play the N64 game from the current screenshot.', bs.system_prompt(route))
        self.assertEqual(bs.hold_for('A', 'play', route), 0.11)
        self.assertEqual(bs.hold_for('UP', 'play', route), 0.35)

    def test_pc_console_and_game_overrides(self):
        raw = {
            'schema': 'phangrade.qa_route.v1',
            'console': 'pc',
            'game': 'vampire_survivors',
            'title': 'Vampire Survivors',
            'controls': {
                'buttons': ['CONFIRM', 'CANCEL', 'UP', 'DOWN', 'LEFT', 'RIGHT', 'WAIT'],
                'keys': {'CONFIRM': 'SPACE', 'DASH': 0x10},
                'hold': {'play': 0.5, 'buttons': {'CONFIRM': 0.08}},
                'prompts': ['Space confirms, Esc pauses, WASD moves.'],
            },
            'steps': [{'id': 'entry', 'goal': 'Start'}, {'id': 'play', 'goal': 'Survive'}],
        }
        route = bp.resolve_route(raw)
        profile = route['_profile']
        self.assertEqual(profile['console'], 'pc')
        self.assertEqual(profile['frame_size'], (384, 216))
        self.assertIsNone(profile['play_button'])
        self.assertEqual(profile['keys']['CONFIRM'], 0x20)
        self.assertEqual(profile['keys']['CANCEL'], 0x1B)
        self.assertEqual(profile['keys']['DASH'], 0x10)
        self.assertEqual(profile['keys']['UP'], ord('W'))
        self.assertIn('Play the PC game from the current screenshot.', bs.system_prompt(route))
        self.assertEqual(bs.hold_for('CONFIRM', 'menu', route), 0.08)
        self.assertEqual(bs.hold_for('UP', 'play', route), 0.5)

    def test_console_subfolder_discovery_and_profile_override(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'profiles').mkdir()
            (root / 'profiles' / 'dreamcast.json').write_text(
                json.dumps({'frame_size': [400, 300], 'keys': {'A': 'SPACE'}}),
                encoding='utf-8',
            )
            guide_dir = root / 'guides' / 'dreamcast'
            guide_dir.mkdir(parents=True)
            (guide_dir / 'powerstone.json').write_text(
                json.dumps({
                    'schema': 'phangrade.qa_route.v1',
                    'game': 'powerstone',
                    'steps': [{'id': 'entry', 'goal': 'Start'}, {'id': 'play', 'goal': 'Fight'}],
                }),
                encoding='utf-8',
            )
            route = bp.load_game_route('powerstone', run_dir=root)
            self.assertEqual(route['console'], 'dreamcast')
            self.assertEqual(route['_profile']['frame_size'], (400, 300))
            self.assertEqual(route['_profile']['keys']['A'], 0x20)
            self.assertIn('Play the Dreamcast game', bs.system_prompt(route))
            self.assertIn('X', route['controls']['buttons'])

    def test_aliases_and_vk_resolution(self):
        self.assertEqual(bp.canonical_console('dc'), 'dreamcast')
        self.assertEqual(bp.canonical_console('xbox360_ppc'), 'xbox360')
        self.assertEqual(bp.canonical_console('windows'), 'pc')
        self.assertEqual(bp.resolve_vk('enter'), 0x0D)
        self.assertEqual(bp.resolve_vk('esc'), 0x1B)
        self.assertEqual(bp.resolve_vk('f12'), 0x7B)
        self.assertEqual(bp.resolve_vk('0x20'), 0x20)
        with self.assertRaises(ValueError):
            bp.resolve_vk('NOT_A_KEY')

    def test_cycle_guard_nudges_non_n64_buttons(self):
        guard = CycleGuard()
        guard.taboo['CONFIRM'] = 3
        choices = ['CONFIRM', 'CANCEL', 'SPACE', 'WAIT']
        action, nudged = guard.enforce('CONFIRM', choices)
        self.assertTrue(nudged)
        self.assertIn(action, ('CANCEL', 'SPACE'))
        self.assertNotEqual(action, 'WAIT')


class UnifiedTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.enterContext(chdir(self.root))

    def cli(self, name, *args):
        command = [sys.executable, str(ROOT / 'tools' / name), *args]
        result = subprocess.run(command, capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr)
        return result.stdout

    def test_entry_points(self):
        for tool in ('blackbox/blackbox_vlm', 'blackbox/blackbox_coop', 'blackbox/blackbox_mapper',
                     'blackbox/server', 'qa/vlm_server', 'qa/ref_compare', 'qa/rdc_inspect', 'qa/run_4stage'):
            with self.subTest(tool=tool):
                self.assertIn('usage:', self.cli(tool + '.py', '--help'))

    def test_server_parity(self):
        for extras in ([], ['--parallel', '3', '--ctx-size', '1024', '--image-min-tokens', '0']):
            args = ['--preset', 'rtx5080-volume', '--print-command', *extras]
            command = json.loads(self.cli('blackbox/server.py', *args))
            self.assertEqual(command, json.loads(self.cli('qa/vlm_server.py', *args)))
            self.assertEqual(command[command.index('--parallel') + 1], '3' if extras else '8')
            self.assertEqual(command[command.index('--ctx-size') + 1], '6144' if extras else '16384')
            self.assertEqual('--image-min-tokens' in command, not extras)

    def test_six_slot_preset(self):
        from local_agent_session import arguments
        from local_scheduler import PRESETS

        def command(preset):
            return json.loads(self.cli('qa/vlm_server.py', '--preset', preset, '--print-command'))

        default = arguments(['--attach-pid', '1']).preset
        self.assertEqual(default, 'rtx5080-6slot')
        self.assertIn(default, PRESETS)
        public = command(default)
        self.assertEqual(public[public.index('--parallel') + 1], '6')
        self.assertEqual(public[public.index('--spec-ngram-simple-size-n') + 1], '3')

    def test_legacy_n64(self):
        route = bp.resolve_route({'launch': {'args': ['--old'], 'rom': 'ignored.z64'}})
        profile = route['_profile']
        self.assertEqual(profile['capabilities']['transport'], 'window')
        self.assertEqual(bp.build_launch_args(profile, route, self.root), ['--old'])
        self.assertEqual(profile['play_button'], (.88, .93))

    def test_capabilities(self):
        Path('profiles').mkdir()
        Path('profiles/n64.json').write_text(json.dumps(dict(capabilities=dict(
            skip_launcher=True, rom_arg=True, load_state=True, audio_dump=True, settings_none=True,
            data_dir=True, no_dialog=True, save_state=True, dump_hashes=True, rdc_frame=True))))
        spec = dict(rom=['oot=one file', 'mm=two'], load_state='intro.state', rdc_frame=123,
                    args=['--audio-dump', 'custom.wav'])
        route = bp.resolve_route(dict(launch=spec, capabilities=dict(fixed_clock=True, retail_parity=True,
                                                                      step_ipc=True, no_dialog=False)))
        profile = route['_profile']
        self.assertIsNone(profile['play_button'])
        self.assertEqual(profile['capabilities']['transport'], 'step_ipc')
        args = bp.build_launch_args(profile, route, self.root, 'testpipe')
        self.assertEqual(args[:4], ['--rom', 'oot=one file', '--rom', 'mm=two'])
        for flag in ('--skip-launcher', '--fixed-clock', '--retail-parity'):
            self.assertIn(flag, args)
        self.assertNotIn('--no-dialog', args)
        for flag, value in {'--settings': 'none', '--data-dir': self.root / 'data', '--load-state': 'intro.state',
                            '--save-state': self.root / 'save.state', '--audio-dump': 'custom.wav',
                            '--dump-hashes': self.root / 'frames.txt', '--step-ipc': 'testpipe',
                            '--rdc-frame': '123', '--rdc-out': self.root}.items():
            self.assertEqual(args.count(flag), 1)
            self.assertEqual(args[args.index(flag) + 1], str(value))

    def test_wire_formats(self):
        for protocol in ('port', 'guide'):
            game = step.StepGame('test.exe', self.root, players=1, protocol=protocol)
            game.pipe = Mock()
            game.pipe.read.return_value = struct.pack('<II', 0, 6)
            game.pads(step.pad('CAM_RIGHT'))
            self.assertEqual(game.advance(6), 6)
            packet = game.pipe.write.call_args.args[0]
            verb, frames, size = step.REQUEST.unpack_from(packet)
            self.assertEqual(frames, 6)
            if protocol == 'guide':
                self.assertEqual((verb.rstrip(b'\0'), size, len(packet)), (b'advance', 0, 36))
                self.assertEqual(packet[24:], step.pad('CAM_RIGHT') + bytes(2))
            else:
                self.assertEqual((verb.rstrip(b'\0'), size, len(packet)), (b'advance2', 2, 34))
            game.close()

    @patch.object(runner, 'gpu_meter', return_value=None)
    def test_stepped_session_and_replay(self, _meter):
        runs = []
        class FakeGame(step.StepGame):
            def start(self):
                self.proc = Mock(pid=10)
                self.proc.poll.return_value = None
                self.inputs = []
                runs.append(self)

            def advance(self, frames):
                self.inputs.append((self.vblank, self.held[0], frames))
                self.vblank += frames

            def rgb(self, size):
                return Image.new('RGB', size, 'grey')

        guide = dict(game='test', schema='test', steps=[dict(id='boot', goal='start'), dict(id='play', goal='run')],
                     launch=dict(rom='{run}/game.z64', env=dict(TEST='{state}')),
                     capabilities=dict(transport='step_ipc', rom_arg=True))
        Path('guides').mkdir()
        Path('guides/test.json').write_text(json.dumps(guide))
        def answer(scene, action):
            return dict(scene=scene, action=action, plan=[action], raw={}), dict(latency_ms=10)
        pool = SimpleNamespace(endpoints=[], ask=Mock(side_effect=[
            answer('menu', 'START'), answer('play', 'RIGHT'), answer('play', 'A')]))
        with patch.object(runner, 'StepGame', FakeGame):
            for trial in (1, 2):
                result = runner.run_job(None, 'test', trial, 'run' + str(trial), pool, guard=False,
                                        max_decisions=3 - trial, save_self_map=True)
                self.assertNotIn('exception', result)
                self.assertEqual(result['summary']['status'], 'ok')
                self.assertEqual(result['summary']['decisions'], 3 - trial)
                self.assertFalse(result['lookahead'])
        self.assertEqual(pool.ask.call_count, 3)
        self.assertNotEqual(runs[0].pipe_path, runs[1].pipe_path)
        for game in runs:
            self.assertEqual(game.args[1:], ['--rom', str(self.root) + '/game.z64', '--step-ipc', game.pipe_path])
            self.assertTrue(Path(game.env['TEST']).is_dir())
            self.assertIn((3, step.pad('START'), 7), game.inputs)
        self.assertTrue(Path('run1/f0003.png').is_file())
        self.assertIn((21, step.pad('A'), 7), runs[1].inputs)
        self.assertTrue(Path('test_self_map.json').is_file())

    @patch.object(runner, 'gpu_meter', return_value=None)
    def test_window_direct_launch(self, _meter):
        route = bp.resolve_route(dict(capabilities=dict(skip_launcher=True), launch=dict(exe='demo.exe')))
        desktop, win = Mock(), Mock()
        desktop.launch.return_value.pid = 10
        desktop.launch.return_value.poll.return_value = None
        win.GameWindow.return_value.reused = 0
        win.GameWindow.return_value.clock = runner.now
        with patch.dict(sys.modules, blackbox_win=win), patch.object(runner, 'load_game_route', return_value=route), \
             patch.object(runner, 'wait_for_picture'), patch.object(runner.Recorder, 'start'), \
             patch.object(runner.time, 'sleep'):
            result = runner.run_job(desktop, 'test', 1, 'job', SimpleNamespace(endpoints=[]), max_decisions=0)
        self.assertNotIn('exception', result)
        self.assertEqual(desktop.launch.call_args.args[1]['args'], ['--skip-launcher'])
        win.press_play.assert_not_called()
        desktop.close.assert_called_once()

    def test_shared_inspection(self):
        run, refs = Path('job'), Path('refs/ares')
        run.mkdir()
        refs.mkdir(parents=True)
        xml = Path('gpu.xml')
        xml.write_text('<capture><chunk name="vkCmdBeginRenderPass" chunkIndex="4">'
                       '<ResourceId name="framebuffer">42</ResourceId></chunk>'
                       '<chunk name="vkCmdSetViewport"><int name="width">320</int></chunk>'
                       '<chunk name="vkCmdDrawIndexed"/><chunk name="vkCmdEndRenderPass"/>'
                       '<chunk name="OMSetRenderTargets"/><chunk name="Draw"/></capture>')
        frame = Image.new('RGB', (320, 240), 'grey')
        frame.save(refs / 'f0003.png')
        frame.save(run / 'f0002.png')
        args = vlm.arguments(['demo', '1', 'job', '--ref-dir', 'refs', '--ref-emu', 'ares',
                              '--window', '1', '--rdc-input', str(xml)])
        for verdict in ('PASS', 'FAIL'):
            result = {}
            vlm.inspect_run('job', result, args)
            self.assertEqual(result['summary']['visual_verdict'], verdict)
            row = json.loads((run / 'visual_diff.json').read_text())['frames'][0]
            self.assertEqual(row['offset'], 1)
            self.assertEqual((len(row['grid']), len(row['grid'][0])), (6, 8))
            if verdict == 'PASS':
                self.assertNotIn('diff', row)
                frame.paste('white', (0, 0, 320, 120))
                frame.save(run / 'f0002.png')
            else:
                self.assertIn('REGION_LEAK_UPPER', row['tags'])
                self.assertIn('GLARE', row['tags'])
                with Image.open(run / row['diff']) as sheet:
                    self.assertEqual(sheet.size, (1952, 510))
        doc = json.loads((run / 'passes.json').read_text())
        self.assertEqual((doc['pass_count'], doc['draw_count']), (2, 2))
        self.assertEqual(doc['passes'][0]['render_targets'], ['42'])
        self.assertEqual(doc['passes'][0]['viewports'], [{'width': '320'}])
        self.assertEqual(vlm.rdc_inspect.parse_xml(xml)['draws'], 2)
        unmatched = vlm.ref_compare.compare_run(run, refs, window=0)
        self.assertEqual(unmatched['verdict'], 'FAIL')
        self.assertEqual(len(unmatched['unmatched']), 1)

    def test_capture_and_conversion(self):
        def fake_run(command, **kwargs):
            if command[1] == 'capture':
                Path('capture1.rdc').write_bytes(b'rdc')
            else:
                Path(command[-1]).write_text('<capture><chunk name="Draw"/></capture>')
            return subprocess.CompletedProcess(command, 0, '', '')
        with patch.object(subprocess, 'run', side_effect=fake_run) as run:
            self.assertEqual(vlm.rdc_inspect.main(['--exe', 'game.exe', '--arg=--test', '--out', '.']), 0)
        launch = run.call_args_list[0].args[0]
        self.assertEqual(launch[1:3], ['capture', '-w'])
        self.assertEqual(launch[-2:], [str(self.root / 'game.exe'), '--test'])
        self.assertEqual(json.loads(Path('passes.json').read_text())['draw_count'], 1)


if __name__ == '__main__':
    unittest.main()
