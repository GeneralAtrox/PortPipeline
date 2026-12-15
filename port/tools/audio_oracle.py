"""Compare two PCM WAV or raw 48 kHz stereo s16le .pcm captures of the same guest ticks. Requires NumPy and SciPy.

Nearest existing: audio_check.py uses Dreamcast mixer traces. This accepts
any console's WAV files and either frame Hz or master Hz plus clocks per tick.
Positive lag means the candidate is late. No gain fitting or time stretching.
"""
import argparse
import json
import math
import wave
from pathlib import Path

import numpy as np
from scipy.fft import rfft
from scipy.signal import resample_poly

RATE = 48000
WINDOW = 960
HOP = 480
HANN = np.hanning(WINDOW).astype('f')
EDGES = 700 * np.expm1(np.linspace(np.log1p(40/700), np.log1p(16000/700), 18))
FREQ = np.fft.rfftfreq(WINDOW, 1/RATE)
FILTERS = np.stack([np.interp(FREQ, [a, b, c], [0, 1, 0])
                    for a, b, c in zip(EDGES, EDGES[1:], EDGES[2:])]).astype('f')


def load(path):
    if Path(path).suffix.lower() == '.pcm':
        data = Path(path).read_bytes()
        if len(data) % 4:
            raise ValueError('incomplete stereo PCM16 frame')
        rate, raw = RATE, np.frombuffer(data, '<i2').reshape(-1, 2)
    else:
        with wave.open(str(path), 'rb') as f:
            if f.getsampwidth() != 2 or f.getnchannels() not in (1, 2):
                raise ValueError(f'{path} requires signed PCM16 mono or stereo')
            rate, count = f.getframerate(), f.getnframes()
            raw = np.frombuffer(f.readframes(count), '<i2').reshape(count, f.getnchannels())
    x = raw.astype('f')
    if rate != RATE:
        d = math.gcd(rate, RATE)
        x = resample_poly(x, RATE//d, rate//d, axis=0)
    if len(x) < RATE//4:
        raise ValueError('need at least 250 ms of PCM')
    return x


def corr(a, b):
    a, b = a - a.mean(), b - b.mean()
    scale = float(np.linalg.norm(a) * np.linalg.norm(b))
    return float(np.clip(a @ b / scale, -1, 1)) if scale else float(np.array_equal(a, b))


def align(a, b):
    # Positive changes in 1 ms energy, smoothed across five bins. Search
    # an onset lag only. Never fit individual beats or trim bad sections.
    def envelope(x):
        power = np.mean(x[:len(x)//48*48].reshape(-1, 48*x.shape[1])**2, axis=1)
        return np.maximum(0, np.diff(np.convolve(np.sqrt(power), np.ones(5), 'valid')))
    p, q = envelope(a), envelope(b)
    n = min(len(p), len(q)) - 50
    lag = max(range(-25, 26), key=lambda i: (corr(p[25+i:25+i+n], q[25:25+n]), -abs(i)))
    a, b = a[max(lag, 0)*48:], b[max(-lag, 0)*48:]
    n = min(len(a), len(b))
    return lag, a[:n], b[:n]


def features(x):
    frames = np.lib.stride_tricks.sliding_window_view(x, WINDOW, axis=0)[::HOP]
    spec = np.abs(rfft(frames * HANN, axis=-1)) / (WINDOW/2)
    energy = np.mean(spec**2, axis=1)
    bands = np.sqrt(energy @ FILTERS.T)
    # Half-wave rectified spectral flux, before mel aggregation.
    dac = np.sqrt(energy[:, (FREQ >= 1000) & (FREQ <= 6000)])
    flux = np.maximum(0, np.diff(dac, axis=0)).sum(axis=1)
    return bands, flux


def pitch(x):
    # Dominant partial per quarter second, quadratic log-magnitude
    # interpolation. Return prominence too, to reject unpitched noise.
    n = RATE//4
    frames = x[:len(x)//n*n].reshape(len(x)//n, n, x.shape[1])
    mag = np.linalg.norm(rfft(frames*np.hanning(n)[None, :, None], axis=1), axis=2)
    mag = mag[:, 15:1501]
    i = mag[:, 1:-1].argmax(axis=1) + 1
    j = np.arange(len(i))
    a, b, c = np.log(1e-9 + mag[j[:, None], i[:, None]+np.arange(-1, 2)]).T
    offset = np.clip(0.5*(a-c)/np.minimum(a-2*b+c, -1e-9), -0.5, 0.5)
    return i+15+offset, mag[j, i] > np.maximum(n, 8*np.sqrt(np.mean(mag**2, axis=1)))


def clicks(x, ref):
    # Count unmatched events, merging adjacent samples of the same spike.
    def spikes(y):
        return np.flatnonzero((np.abs(np.diff(y, n=2, axis=0)) > 14000).any(axis=1))
    a, b = spikes(x), spikes(ref)
    j = np.searchsorted(b, a-48)
    missed = a[j == np.searchsorted(b, a+49)]
    return int(bool(len(missed)) + np.count_nonzero(np.diff(missed) > 48))


def db_difference(a, b):
    # One PCM quantisation step is the floor, including in silent bands.
    def rms(x):
        return np.maximum(1., np.sqrt(np.mean(x*x, axis=0, dtype=np.float64)))
    return 20*np.log10(rms(a)/rms(b))


def silence_gaps(x, y):
    """Count runs where all candidate channels drop out for at least 10 ms.
    Subtract matching silence before counting, including at either edge.
    """
    def runs(z):
        edges = np.flatnonzero(np.diff(np.r_[False, np.all(z == 0, axis=1), False]))
        return [(i, j) for i, j in zip(edges[::2], edges[1::2]) if j-i >= RATE//100]

    silent = np.all(x == 0, axis=1)
    for i, j in runs(y):
        silent[i:j] = False
    edges = np.flatnonzero(np.diff(np.r_[False, silent, False]))
    return int(np.count_nonzero(edges[1::2] - edges[::2] >= RATE//100))


def shift(x, y, limit_s):
    """Samples of y to skip (negative: of x) so that the two 10 ms energy envelopes correlate
    best, within +-limit_s. For a reference from another emulator, whose loads take other times."""
    def envelope(z):
        n = len(z)//480
        return np.sqrt(np.mean(z[:n*480].reshape(n, -1).astype('d')**2, axis=1))
    a, b = envelope(x), envelope(y)

    def score(lag):
        p, q = a[max(-lag, 0):], b[max(lag, 0):]
        n = min(len(p), len(q))
        return (corr(p[:n], q[:n]) if n > 100 else -2, -abs(lag))

    limit = int(limit_s*100)
    return max(range(-limit, limit+1), key=score)*480


def channels(x, y):
    """Per-channel RMS of candidate minus reference in dB, one PCM step the floor."""
    return db_difference(x, y).tolist()


def similarity(x, y):
    """Median and 5th percentile of 20 ms mel-spectrum cosines, and the onset correlation."""
    n = min(len(x), len(y))
    a, u = features(x[:n] - x[:n].mean(axis=0, dtype='d'))
    b, v = features(y[:n] - y[:n].mean(axis=0, dtype='d'))
    aa, bb = np.log1p(a), np.log1p(b)
    den = np.linalg.norm(aa, axis=1)*np.linalg.norm(bb, axis=1)
    active = np.maximum(a.max(axis=1), b.max(axis=1)) > 1
    scores = (np.sum(aa*bb, axis=1)/np.maximum(den, 1e-12))[active]
    low, median = np.percentile(np.clip(scores, 0, 1), [5, 50]) if len(scores) else (1., 1.)
    return dict(spectral_median=float(median), spectral_p05=float(low), onset_r=corr(u, v))


def levels(x):
    # Include DC and count interleaved samples, before centring or alignment.
    amplitude = np.abs(x.astype('d'))
    rms = max(1., np.sqrt(np.mean(amplitude**2)))
    return dict(rms_dbfs=float(20*np.log10(rms/32768)),
                crest_db=float(20*np.log10(max(1., amplitude.max())/rms)),
                ceiling_hit_pct=float(100*np.mean(amplitude >= 31900)),
                soft_knee_pct=float(100*np.mean(amplitude >= 28672)))


def ambience(x, y):
    """Broad-band gain changes and change in mid/high ratio, independent of pitch."""
    def power(z):
        windows = np.lib.stride_tricks.sliding_window_view(z, WINDOW, axis=0)[::HOP]
        spectrum = np.mean(np.abs(rfft(windows*HANN, axis=-1)/WINDOW)**2,
                           axis=(0, 1), dtype='d')
        return np.array([max(1., spectrum[(FREQ >= lo) & (FREQ < hi)].sum())
                         for lo, hi in ((40, 250), (250, 4000), (4000, 16000))])

    a, b = levels(x), levels(y)
    _, aligned, ref = align(x, y)
    bands = 10*np.log10(power(aligned)/power(ref))
    return dict(rms_dbfs_cand=a['rms_dbfs'], rms_dbfs_ref=b['rms_dbfs'],
                low_mid_high_db=bands.tolist(), mid_high_tilt_db=float(bands[1]-bands[2]),
                crest_delta_db=a['crest_db']-b['crest_db'],
                ceiling_hit_pct=a['ceiling_hit_pct'], soft_knee_pct=a['soft_knee_pct'],
                unmatched_silence_gaps=silence_gaps(aligned, ref))


def compare(candidate, reference, crystal_hz, frames, clocks=1):
    if not (crystal_hz > 0 and frames > 0 and clocks > 0):
        raise ValueError('invalid timing')
    expected = round(frames*clocks*RATE/crystal_hz)
    x, y = load(candidate), load(reference)
    balance = ambience(x, y)
    actual, ref_count = len(x), len(y)
    clip = abs(float(np.mean(np.abs(x) >= 32767) - np.mean(np.abs(y) >= 32767)))
    x -= x.mean(axis=0, dtype='d')
    y -= y.mean(axis=0, dtype='d')
    lag, x, y = align(x, y)
    a, u = features(x)
    b, v = features(y)
    aa, bb = np.log1p(a), np.log1p(b)
    den = np.linalg.norm(aa, axis=1)*np.linalg.norm(bb, axis=1)
    active = np.maximum(a.max(axis=1), b.max(axis=1)) > 1
    scores = (np.sum(aa*bb, axis=1)/np.maximum(den, 1e-12))[active]
    low, med = np.percentile(np.clip(scores, 0, 1), [5, 50]) if len(scores) else (0., 0.)
    onset = corr(u, v)
    px, mx = pitch(x)
    py, my = pitch(y)
    cents = 1200*np.log2(px[mx & my]/py[mx & my])
    drift = float(np.median(cents)) if len(cents) else None
    bands = db_difference(a, b)
    rms = float(db_difference(x.ravel(), y.ravel()))
    unmatched = clicks(x, y)
    checks = dict(duration=abs(actual-expected) <= 2, reference=abs(ref_count-expected) <= 1200,
                  cosine=med >= .965, p05=low >= .90, rms=abs(rms) <= 1.5,
                  bands=np.all(np.abs(bands) <= np.where(EDGES[1:-1] > 10000, 2.5, 1.5)),
                  onset=onset >= .93, pitch=(abs(drift) <= 2 if drift is not None else not (mx.any() or my.any())),
                  clicks=unmatched == 0, clipping=clip <= .0005)
    return dict(**balance, samples=actual, expected=expected, reference_samples=ref_count, lag_ms=lag,
                median=float(med), p05=float(low), rms_db=rms, band_db=bands.tolist(),
                onset_r=onset, pitch_cents=drift, pitched_windows=len(cents),
                unmatched_clicks=unmatched, clipping_delta=clip,
                failed=[k for k, ok in checks.items() if not ok])


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('candidate', type=Path)
    ap.add_argument('reference', type=Path)
    ap.add_argument('crystal_hz', type=float)
    ap.add_argument('frames', type=int)
    ap.add_argument('--clocks', type=int, default=1)
    result = compare(**vars(ap.parse_args()))
    print(json.dumps(result, indent=2, allow_nan=False))
    raise SystemExit(bool(result['failed']))
