"""Synthetic overlay swaps, control transfers and instruction guards.

Nearest existing: test_overlay_slots.py exercises the function translator.
These checks exercise the context-preserving block output.
"""
import contextlib
import io
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import overlay_blocks as ob


class OverlayBlocks(unittest.TestCase):
    def generate(self, images, pc="06060000", base="06060000"):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / 'sat_chunks.txt').write_text('txchunk_000.c\n')
            (root / 'entries').write_text(pc + '\n')
            argv = ['overlay_blocks.py', '--gen', tmp]
            for i, words in enumerate(images):
                image = root / f'{i}.bin'
                image.write_bytes(struct.pack(f'>{len(words)}H', *words))
                argv += ['--overlay', str(image), base, str(root / 'entries')]
            with patch.object(sys, 'argv', argv), contextlib.redirect_stdout(io.StringIO()):
                ob.main()
            self.assertTrue((root / 'sat_chunks.txt').read_text().startswith('txchunk_000.c\n'))
            self.assertIn('b->op == op', (root / 'sat_blocks_gen.h').read_text())
            return ''.join(f.read_text() for f in sorted(root.glob('txchunk_*.c')))

    def test_split_at_first_difference_and_convergence(self):
        # Same MOV, then two different ADDs, then a common return with a delay slot.
        body = self.generate([(0xe001, 0x7002, 0x000b, 9), (0xe001, 0x7003, 0x000b, 9)])
        for symbol in ['06060000_e001', '06060002_7002', '06060002_7003',
                       '06060004_000b', '06060006_0009']:
            self.assertEqual(body.count('int sat_b_' + symbol + '(Ctx *x'), 1)

        # An indirect shift count selects a suffix, or the return for zero.
        for word in [0x4000, 0x4020, 0x4001, 0x4021]:
            body = self.generate([(word, word, word, 0x000b, 9)])
            for pc in range(0x06060000, 0x06060008, 2):
                self.assertIn(f'int sat_b_{pc:08x}_', body)

    def test_live_pool_and_guard(self):
        body = self.generate([(0xd101, 0x7103, 0x000b, 9, 0x1234, 0x5678)])
        self.assertIn(f'sat_block_long({0x06060008}u)', body)
        self.assertIn(f'sat_block_continue(x, c, ip, {0x06060002}u, {0x7103}u)', body)
        self.assertIn('x->tgt = x->pr; return K_RET;', body)

        # DIV1 must stay inside the block and publish both Q and T.
        body = self.generate([(0x7103, 0x3124, 0x000b, 9)])
        self.assertIn('u32 d_ = x->R[2];', body)
        self.assertIn('sq = q_ ^ sm ^ c_; t = sq == sm;', body)
        self.assertIn('c->sr = (c->sr & ~256u) | (sq << 8)', body)
        self.assertIn('c->sr = (c->sr & ~1u) | (t << 0)', body)

    def test_guard_miss_redispatches_only_outside_slot(self):
        body = self.generate([(0x7001, 0x7201, 0x000b, 9)])
        self.assertIn('return ip ? K_REDISPATCH : K_NONE;', body)

    def test_reject_bad_entry_or_bank(self):
        for pc, base in [('06060001', '06060000'), ('06060004', '06060000'),
                         ('060ffffe', '060ffffe'), ('05c00000', '05c00000')]:
            with self.subTest(pc=pc), self.assertRaises(ValueError):
                self.generate([(0x000b, 9)], pc, base)


if __name__ == '__main__':
    unittest.main()
