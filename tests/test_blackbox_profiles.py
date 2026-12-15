import json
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


if __name__ == '__main__':
    unittest.main()
