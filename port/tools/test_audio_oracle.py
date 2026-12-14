"""Synthetic controls and planted errors for the shared PCM oracle."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
import wave

import numpy as np
from audio_oracle import RATE, compare


class AudioOracle(unittest.TestCase):
    def setUp(self):
        folder = TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.t = np.arange(3*RATE)/RATE
        self.tone = 3900*np.sin(2*np.pi*440*self.t)
        self.drums = np.zeros_like(self.t)
        for i in [5240, 25100, 43250, 66600, 88000, 114500, 134800]:
            t = self.t[:3600]
            self.drums[i:i+len(t)] = 5400*np.exp(-46*t)*np.sin(2*np.pi*3100*t)
        self.clean = self.tone+self.drums

    def wav(self, name, data, rate=RATE):
        path = self.root/name
        with wave.open(str(path), 'wb') as f:
            f.setparams((1, 2, rate, 0, 'NONE', ''))
            f.writeframes(data.astype('<i2').tobytes())
        return path

    def check(self, x, y=None):
        return compare(self.wav('x.wav', x), self.wav('y.wav', self.clean if y is None else y),
                       60, 180)

    def roar(self):
        return np.random.default_rng(48).normal(0, 1600, len(self.t))

    def test_unpitched_pcm(self):
        roar = self.roar()
        path = self.root/'x.pcm'
        np.repeat(roar.astype('<i2'), 2).tofile(path)
        r = compare(path, self.wav('y.wav', roar), 60, 180)
        self.assertIsNone(r['pitch_cents'])
        self.assertFalse(r['failed'], r)
        self.assertAlmostEqual(r['rms_dbfs_cand'], r['rms_dbfs_ref'])
        self.assertAlmostEqual(r['crest_delta_db'], 0)

    def test_mid_swamp(self):
        roar = self.roar()
        spec = np.fft.rfft(roar)
        f = np.fft.rfftfreq(len(roar), 1/RATE)
        spec[(f >= 250) & (f < 4000)] *= 10**.2
        r = self.check(np.fft.irfft(spec), roar)
        self.assertAlmostEqual(r['low_mid_high_db'][1], 4, delta=.1)
        self.assertAlmostEqual(r['mid_high_tilt_db'], 4, delta=.1)

    def test_ceiling(self):
        r = self.check(np.sign(self.roar())*32000)
        self.assertEqual(r['ceiling_hit_pct'], 100)

    def test_dc_knee(self):
        for sign in (-1, 1):
            r = self.check(np.full_like(self.t, sign*28672))
            self.assertEqual(r['soft_knee_pct'], 100)
            self.assertEqual(r['ceiling_hit_pct'], 0)

    def test_dropout(self):
        x = self.roar()
        y = x.copy()
        x[4000:4576] = 0
        self.assertEqual(self.check(x, y)['unmatched_silence_gaps'], 1)
        self.assertEqual(self.check(x, x)['unmatched_silence_gaps'], 0)

    def test_lag_and_dc(self):
        result = self.check(np.roll(self.clean, 720)+50)
        self.assertEqual(result['lag_ms'], 15)
        self.assertFalse(result['failed'], result)

    def test_rate(self):
        t = np.arange(3*44100)/44100
        y = self.wav('ref.wav', 3900*np.sin(2*np.pi*440*t), 44100)
        r = compare(self.wav('cand.wav', self.tone), y, 60, 180)
        self.assertEqual(r['reference_samples'], len(self.tone))
        self.assertAlmostEqual(r['pitch_cents'], 0, delta=.1)

    def test_dropped_dac_drums(self):
        self.assertIn('onset', self.check(self.tone)['failed'])

    def test_pitch(self):
        bad = 3900*np.sin(2*np.pi*440*2**(8/1200)*self.t)
        self.assertIn('pitch', self.check(bad+self.drums)['failed'])

    def test_click(self):
        bad = self.clean.copy()
        bad[50001] += 20000
        self.assertIn('clicks', self.check(bad)['failed'])
        self.assertFalse(self.check(bad, bad)['failed'])

    def test_clock(self):
        self.assertIn('duration', self.check(self.clean[:-3])['failed'])
        self.assertNotIn('duration', self.check(self.clean[:-2])['failed'])

    def test_gain_and_silence(self):
        self.assertIn('rms', self.check(self.clean*.75)['failed'])
        self.assertIn('cosine', self.check(self.t*0, self.t*0)['failed'])


if __name__ == '__main__':
    unittest.main()
