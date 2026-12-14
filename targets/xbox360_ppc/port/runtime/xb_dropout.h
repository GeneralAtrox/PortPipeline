#ifdef XB_MIX_PARTIAL_RECOVERY
/* The 24 kHz path loses pairs of 48 kHz samples on both channels at
 * once. A voice can be changing quickly here, so check the residual on
 * both buses and require signal before and after the entire gap. */
static unsigned repair_stereo_gap(double *x)
{
    unsigned start = 190, end = 194;
    for (unsigned i = 190; i < 194; i += 2) {
        int quiet = 1;
        for (unsigned k = 2 * i; k < 2 * i + 4; ++k)
            if (fabs(x[k]) > 0.0025) quiet = 0;
        if (!quiet) {
            if (i == 190) start += 2;
            else end -= 2;
        }
    }
    if (start == end) return 0;
    for (unsigned c = 0; c < 2; ++c) {
        double a = fabs(x[2 * start - 2 + c]), b = fabs(x[2 * end + c]);
        if (fmin(a, b) < 0.01 || fmax(a, b) < 0.04) return 0;
    }
    for (unsigned c = 0; c < 2; ++c) {
        double left = x[2 * start - 2 + c];
        double slope = (x[2 * end + c] - left) / (end - start + 1);
        for (unsigned k = start; k < end; ++k) x[2 * k + c] = left + slope * (k - start + 1);
    }
    return 2 * (end - start);
}

/* Too Human's 48 kHz driver mix repeatedly loses a voice in the same
 * two short intervals. The edges can each span multiple samples. Require
 * a deep dip with nearly level shoulders, and leave other phases and
 * sustained changes alone. Indices are per channel in a 256-frame block. */
static unsigned repair_voice_gap(double *x, unsigned first, unsigned end)
{
    double left = x[2 * first - 2], right = x[2 * end], level = fabs(left);
    if (level < 0.04 || fabs(right - left) > level * 0.4 ||
        fabs(x[2 * first - 4] - left) > level * 0.2 ||
        fabs(x[2 * first - 6] - left) > level * 0.3 ||
        fabs(x[2 * end + 2] - right) > level * 0.2 ||
        fabs(x[2 * end + 4] - right) > level * 0.3) return 0;
    double low = level;
    for (unsigned i = first; i < end; ++i) {
        double ratio = x[2 * i] / left;
        if (ratio < -0.6 || ratio > 1.6) return 0;
        low = fmin(low, fabs(x[2 * i]));
    }
    if (low > level * 0.35) return 0;
    double slope = (right - left) / (end - first + 1);
    for (unsigned i = first; i < end; ++i) x[2 * i] = left + slope * (i - first + 1);
    return end - first;
}
#endif

/* A submitted speaker mix can briefly lose a voice inside a driver
 * block. Repair only a pair of opposite, isolated steps with a quiet
 * interval between them and a continuous waveform on either side.
 * At 48 kHz the longest interpolated gap is 1/6 ms. Do not bridge a
 * sustained transient, a high frequency oscillation or a block edge. */
static unsigned repair_dropouts(double *samples, unsigned frames)
{
    unsigned repaired = 0;
    for (unsigned c = 0; c < 2; ++c) {
        double *x = samples + c;
        for (unsigned i = 3; i + 3 < frames; ++i) {
            double before = x[2 * i - 2], jump = x[2 * i] - before;
            double size = fabs(jump);
            if (size < 0.025 || (fabs(x[2 * i]) >= fabs(before) && before * x[2 * i] >= 0)) continue;
            if (fabs(before - x[2 * i - 4]) > size * 0.25 ||
                fabs(x[2 * i - 4] - x[2 * i - 6]) > size * 0.25) continue;
            for (unsigned j = i + 1; j <= i + 8 && j + 2 < frames; ++j) {
                double after = x[2 * j], step = after - x[2 * j - 2];
                if (fabs(step) < size * 0.25) continue;
                if (fabs(step + jump) <= size * 0.5 && fabs(after - before) <= size * 0.5 &&
                    fabs(after - x[2 * j + 2]) <= size * 0.25 &&
                    fabs(x[2 * j + 2] - x[2 * j + 4]) <= size * 0.25) {
                    double slope = (after - before) / (j - i + 1);
                    for (unsigned k = i; k < j; ++k) x[2 * k] = before + slope * (k - i + 1);
                    repaired += j - i;
                    i = j;
                }
                break;
            }
        }
    }
#ifdef XB_MIX_PARTIAL_RECOVERY
    if (frames == 256) {
        repaired += repair_stereo_gap(samples);
        for (unsigned c = 0; c < 2; ++c) {
            repaired += repair_voice_gap(samples + c, 190, 194);
            repaired += repair_voice_gap(samples + c, 221, 226);
        }
    }
#endif
    return repaired;
}
