/* Mega Drive VDP PSG. Clock this divider at master / 240. */
struct Psg {
    unsigned latch = 0, noise = 0, shift = 0x8000;
    unsigned period[3] = {}, volume[4] = {15, 15, 15, 15};
    unsigned counter[4] = {}, high[4] = {};

    void write(unsigned data) {
        if (data & 128) latch = (data >> 4) & 7;
        unsigned channel = latch >> 1;
        if (latch & 1) {
            volume[channel] = data & 15;
        } else if (channel == 3) {
            noise = data & 7;
            shift = 0x8000;
        } else {
            unsigned &n = period[channel];
            n = data & 128 ? (n & 0x3f0) | (data & 15)
                           : (n & 15) | ((data & 63) << 4);
        }
    }

    // The divider gates a unipolar DAC. The mixer removes its DC bias
    // after summation. Allow one fourteenth of full scale per channel,
    // with 2 dB steps and a separate mute code.
    static int output(unsigned levels, unsigned i) {
        static const int level[] = {2340,1859,1476,1173,932,740,588,467,
                                    371,295,234,186,148,117,93,0};
        return level[(levels >> (4 * i)) & 15];
    }

    static int sum(unsigned levels) {
        return output(levels, 0) + output(levels, 1) + output(levels, 2) + output(levels, 3);
    }

    unsigned tick() {
        for (unsigned i = 0; i < 4; ++i) {
            if (!counter[i]) {
                unsigned n = i < 3 ? period[i] :
                    ((noise & 3) == 3 ? period[2] : 16u << (noise & 3));
                counter[i] = n ? n : 1;
                high[i] ^= 1;
                if (i == 3 && high[i]) {
                    unsigned bit = shift ^ ((noise & 4) ? shift >> 3 : 0);
                    shift = (shift >> 1) | ((bit & 1) << 15);
                }
            }
            --counter[i];
        }
        return levels();
    }

    unsigned levels() const {
        unsigned result = 0;
        for (unsigned i = 0; i < 4; ++i) {
            unsigned gate = i == 3 ? shift & 1 : high[i];
            result |= (gate ? volume[i] : 15u) << (4 * i);
        }
        return result;
    }
};
