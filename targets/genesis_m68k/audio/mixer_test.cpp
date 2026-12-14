/* Nearest existing: z80_bus_test.c covers scheduling without a PCM sink.
   Exercise the real 48 kHz output and both save-state blocks. */
#include "audio.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <vector>

static uint8_t rom[1], ram[65536];
static std::vector<int16_t> pcm;

static void receive(void *, int16_t left, int16_t right) {
    assert(left == right);
    pcm.push_back(left);
}

static GenAudio *start(int pal, const GenStemMix *mix, unsigned period) {
    gen_audio_configure(mix);
    pcm.clear();
    GenAudio *a = gen_audio_create(rom, sizeof rom, ram, pal, receive, nullptr);
    assert(a);
    // FM held in reset. Change the first tone at full volume.
    gen_audio_write(a, 0xc00011, uint8_t(0x80 | (period & 15)));
    gen_audio_write(a, 0xc00011, uint8_t(period >> 4));
    gen_audio_write(a, 0xc00011, 0x90);
    return a;
}

static std::vector<int16_t> tone(int pal, const GenStemMix *mix, unsigned period) {
    GenAudio *a = start(pal, mix, period);
    uint32_t hz = pal ? 53203424 : 53693175;
    gen_audio_advance(a, hz / 4);
    assert(pcm.size() >= 11999 && pcm.size() <= 12000);
    gen_audio_destroy(a);
    return pcm;
}

static void restore(int pal, const GenStemMix &mix) {
    GenAudio *a = start(pal, &mix, 127);
    gen_audio_advance(a, 240 * 256 + 37);
    // A pending write must not leak into the previously latched level.
    gen_audio_write(a, 0xc00011, 0x94);
    std::vector<uint8_t> data(gen_audio_state(a, nullptr, 0, 0));
    uint32_t n = uint32_t(data.size());
    int64_t state[4];
    assert(gen_audio_state(a, data.data(), n, 0) == n);
    gen_audio_mix_state(a, state, 0);
    pcm.clear();
    gen_audio_advance(a, 134567);
    auto first = pcm;
    assert(gen_audio_state(a, data.data(), n, 1) == n);
    gen_audio_mix_state(a, state, 1);
    pcm.clear();
    for (int i = 0; i < 134; ++i) gen_audio_advance(a, 1000);
    gen_audio_advance(a, 567);
    assert(!first.empty() && pcm == first);
    gen_audio_destroy(a);
}

static void dac_step(int pal, const GenStemMix *mix, bool silent) {
    GenAudio *a = start(pal, mix, 127);
    gen_audio_write(a, 0xc00011, 0x9f);
    gen_audio_write(a, 0xa11100, 1);
    gen_audio_write(a, 0xa11200, 1);
    gen_audio_write(a, 0xa04002, 0xb6);
    gen_audio_write(a, 0xa04003, 0xc0);
    gen_audio_advance(a, 1500);
    gen_audio_write(a, 0xa04000, 0x2b);
    gen_audio_write(a, 0xa04001, 0x80);
    gen_audio_advance(a, 1500);
    gen_audio_write(a, 0xa04000, 0x2a);
    gen_audio_write(a, 0xa04001, 0x80);
    gen_audio_advance(a, 12000000);
    pcm.clear();
    gen_audio_write(a, 0xa04001, 0xff);
    gen_audio_advance(a, 48000);
    assert(pcm.size() > 30);
    if (silent) {
        for (int value : pcm) assert(value >= -1 && value <= 1);
    } else {
        // One DAC step must rise over several samples before AC decay.
        assert(pcm[0] >= -1 && pcm[0] < 2000);
        assert(pcm[1] > pcm[0] && pcm[4] > pcm[1] && pcm[9] > pcm[4]);
        assert(pcm[9] > 4600 && pcm[9] < 5400 && pcm.back() < pcm[9]);
    }
    gen_audio_destroy(a);
}

int main() {
    for (int pal = 0; pal <= 1; ++pal) {
        GenStemMix mix{1, {1,1,1,1,1,1}, 1, {1,1,1,1}};
        auto audible = tone(pal, nullptr, 127);
        assert(audible == tone(pal, &mix, 127));
        assert(*std::max_element(audible.begin() + 8000, audible.end()) > 900);
        auto carrier = tone(pal, nullptr, 1);
        assert(*std::max_element(carrier.begin(), carrier.end()) > 900);
        for (auto it = carrier.begin() + 8000; it != carrier.end(); ++it)
            assert(*it >= -1 && *it <= 1);
        mix.psg[0] = 0;
        for (int value : tone(pal, &mix, 127)) assert(!value);
        mix.psg[0] = 0.5f;
        restore(pal, mix);
        dac_step(pal, nullptr, false);
        mix.dac = 0;
        dac_step(pal, &mix, true);
    }
    gen_audio_configure(nullptr);
    puts("PASS PAL/NTSC DAC step, audible tone, carrier rejection, bypass, mute and split-clock restore");
}
