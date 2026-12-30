#include "audio.h"
#include <new>
#include <cstring>
#include <vector>
#include "ymfm_opn.h"
#define CHIPS_IMPL
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable:4702) // chips ends unreachable branches with __assume(0), return
#endif
#include "z80.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
#include "psg.h"

static GenStemMix controls;
static bool stems, fm_stems, psg_stems;

void gen_audio_configure(const GenStemMix *mix) {
    stems = mix != nullptr;
    fm_stems = psg_stems = false;
    if (!mix) return;
    controls = *mix;
    fm_stems = controls.dac != 1;
    for (float gain : controls.fm) if (gain != 1) fm_stems = true;
    for (float gain : controls.psg) if (gain != 1) psg_stems = true;
}

// FM output feeds operator 1 back into the next tick. Preserve that path
// for every enabled channel, skipping only the per-channel DAC mix.
struct Synth : ymfm::ym2612 {
    using ym2612::ym2612;
    // Keep ymfm's clock, pan, 9-bit clipping and ladder curve. Each operator
    // runs once even at zero gain. DAC replaces FM6 only while 2B is enabled.
    void generate_stems(output_data &out) {
        m_fm.clock(fm_engine::ALL_CHANNELS);
        float sum[2]{};
        output_data channel;
        for (unsigned i = 0; i < (m_dac_enable ? 5u : 6u); ++i) {
            m_fm.output(channel.clear(), 5, 256, 1u << i);
            for (unsigned side = 0; side < 2; ++side)
                sum[side] += controls.fm[i] * dac_discontinuity(channel.data[side]);
        }
        if (m_dac_enable) {
            int dac = int16_t(m_dac_data << 7) >> 7;
            sum[0] += controls.dac * dac_discontinuity(m_fm.regs().ch_output_0(0x102) ? dac : 0);
            sum[1] += controls.dac * dac_discontinuity(m_fm.regs().ch_output_1(0x102) ? dac : 0);
        }
        for (unsigned side = 0; side < 2; ++side)
            out.data[side] = int(sum[side] * 8192 / (6 * 65));
    }

    void clock_muted() {
        output_data scratch;
        m_fm.clock(fm_engine::ALL_CHANNELS);
        m_fm.output(scratch.clear(), 5, 256, m_dac_enable ? 31 : 63);
    }
};

// Keep the pulse and its clock domain together in the saved IRQ word.
// Old states and native-rate pulses use untagged board clocks.
static constexpr uint32_t irq_bus_pause = 1u << 31;

struct ChipState {
    uint32_t waits = 0;
    GenAudioStats stats{};
    z80_t cpu{};
    uint64_t pins = z80_init(&cpu);
    uint8_t zram[8192]{};
    uint32_t bank = 0, irq = 0, remainder = 0, phase = 0;
    bool requested = false, reset = true;
    uint64_t now = 0, busy = 0, timer[2]{}, next_fm = 1008, next_psg = 240;

    uint8_t reg = 0;
    Psg psg;
    // Four latched attenuations, including the square/noise gate. A
    // register write between divider edges must not change this sample.
    unsigned tone = 0xffff;
};

// The mixer runs each RC low-pass at its source clock, before rate
// conversion. Use the 3.39 kHz board approximation and unity YM level.
// Coefficients are dt / (RC + dt) in Q16, history in Q8.
static int coefficient(unsigned hz, unsigned clocks) {
    constexpr double omega = 6.283185307179586 * 3390;
    return int(65536 * omega * clocks / (hz + omega * clocks) + 0.5);
}

struct Filter {
    int32_t previous, current;

    void push(int value, int alpha) {
        previous = current;
        current += int32_t((int64_t(value) * 256 - previous) * alpha / 65536);
    }

    // The PCM edge precedes the end of the current Z80 tick by phase/48000
    // master clocks. Interpolate one source period behind that edge.
    int sample(int elapsed, int period, unsigned phase) const {
        int fraction = elapsed * 48000 - int(phase);
        if (fraction <= 0) return previous / 256;
        return int((previous + (int64_t(current) - previous) * fraction / (period * 48000)) / 256);
    }
};

struct Mixer {
    Filter fm[2], psg;
    int32_t dc[2];
};

struct GenAudio : ymfm::ymfm_interface, ChipState {
    const uint8_t *rom;
    uint32_t length, hz;
    uint8_t *ram;
    GenPcm sink;
    void *user;
    Synth fm;
    Mixer mixer{};
    const int fm_alpha = coefficient(hz, 1008);
    const int psg_alpha = coefficient(hz, 240);
    bool muted = false;

    GenAudio(const uint8_t *cart, uint32_t size, uint8_t *work, int pal,
             GenPcm output, void *context)
        : rom(cart), length(size), hz(pal ? 53203424 : 53693175),
          ram(work), sink(output), user(context), fm(*this) {
        fm.reset();
    }

    void ymfm_set_timer(uint32_t i, int32_t duration) override {
        timer[i] = duration < 0 ? 0 : now + 7ull * duration;
    }
    void ymfm_set_busy_end(uint32_t clocks) override { busy = now + 7ull * clocks; }
    bool ymfm_is_busy() override { return now < busy; }

    void set_reset(bool asserted) {
        if (asserted && (irq & irq_bus_pause)) irq = 0;
        if (asserted && !reset) {
            waits = 0;
            pins = z80_reset(&cpu);
            fm.reset();
            fm.write(0, 0x2b);
            fm.write(1, 0);
            busy = timer[0] = timer[1] = reg = 0;
        }
        reset = asserted;
    }

    uint8_t read(unsigned a) {
        if (a < 0x4000) return zram[a & 8191];
        if (a < 0x6000) return fm.read_status();
        if (a >= 0x8000) {
            unsigned target = bank | (a & 32767);
            if (target >= 0xe00000) return ram[target & 65535];
            if (target < length) return rom[target];
        }
        return 255;
    }

    void write(unsigned a, uint8_t v) {
        if (a < 0x4000) zram[a & 8191] = v;
        else if (a < 0x6000) {
            if (!(a & 1)) reg = (a & 2) ? 0 : v;
            else {
                ++stats.fm_writes;
                if (reg == 0x2a && !(a & 2)) ++stats.dac_writes;
            }
            fm.write(a & 3, v);
        } else if (a < 0x6100) {
            bank = ((bank >> 1) & 0x7f8000) | ((v & 1u) << 23);
        } else if ((a & 0xfff9) == 0x7f11) {
            psg.write(v);
            ++stats.psg_writes;
        } else if (a >= 0x8000 && bank >= 0xe00000) ram[a & 65535] = v;
    }

    void tick_cpu() {
        ++stats.z80_ticks;
        pins = z80_tick(&cpu, irq ? pins | Z80_INT : pins & ~Z80_INT);
        unsigned a = Z80_GET_ADDR(pins);
        if (pins & Z80_MREQ) {
            if (pins & Z80_RD) {
                if (a >= 0x8000 && (bank | (a & 32767)) < length) {
                    ++stats.bank_reads;
                    waits = 3; // 45 master clocks on the shared cartridge bus
                }
                uint8_t v = read(a);
                Z80_SET_DATA(pins, v);
            } else if (pins & Z80_WR) write(a, Z80_GET_DATA(pins));
        } else if (pins & Z80_IORQ) {
            if (pins & Z80_M1) {
                ++stats.irq_acks;
                if (irq & irq_bus_pause) irq = 0;
            }
            Z80_SET_DATA(pins, 255);
        }
    }

    static int psg_level(unsigned latched) {
        if (!psg_stems) return Psg::sum(latched);
        float sum = 0;
        for (unsigned i = 0; i < 4; ++i) sum += controls.psg[i] * Psg::output(latched, i);
        return int(sum);
    }

    void clock_fm() {
        if (muted || !sink) {
            if (!reset) fm.clock_muted();
            return;
        }
        Synth::output_data sample{};
        if (!reset && fm_stems) fm.generate_stems(sample);
        else if (!reset) fm.generate(&sample);
        for (unsigned i = 0; i < 2; ++i) mixer.fm[i].push(sample.data[i], fm_alpha);
    }

    int16_t mix(unsigned side, int psg_sample) {
        int elapsed = 1008 - int(next_fm - now);
        int x = mixer.fm[side].sample(elapsed, 1008, phase) + psg_sample;
        // AC coupling removes both the ladder offset and PSG bias.
        int32_t &dc = mixer.dc[side];
        dc += x - dc / 512;
        int y = x - dc / 512;
        if (stems) y = int(y * controls.master);
        return int16_t(y < -32768 ? -32768 : y > 32767 ? 32767 : y);
    }

    void tick() {
        now += 15;
        for (unsigned i = 0; i < 2; ++i) {
            if (timer[i] && now >= timer[i]) {
                timer[i] = 0;
                m_engine->engine_timer_expired(i);
            }
        }
        if (!reset && !requested) {
            if (waits) --waits, ++stats.bank_waits;
            else tick_cpu();
        }
        // At higher field rates the 68000 reaches BUSREQ in a fraction
        // of the Z80 clocks. Preserve the rest of this one scanline of
        // interrupt opportunity across the hold, until the first ACK.
        if (irq && (!(irq & irq_bus_pause) || !requested)) {
            if (--irq == irq_bus_pause) irq = 0;
        }
        if (now >= next_fm) {
            next_fm += 7 * 144;
            clock_fm();
        }
        if (now >= next_psg) {
            next_psg += 240;
            unsigned last = tone;
            tone = psg.tick();
            // A two-tap average nulls the divider's period-one carrier
            // (~111 kHz), preserving its volume envelope without foldback.
            if (sink && !muted)
                mixer.psg.push((psg_level(last) + psg_level(tone)) / 2, psg_alpha);
        }
        phase += 15 * 48000;
        if (phase >= hz) {
            phase -= hz;
            ++stats.samples;
            if (sink && !muted) {
                int p = mixer.psg.sample(240 - int(next_psg - now), 240, phase);
                sink(user, mix(0, p), mix(1, p));
            }
        }
    }
};

GenAudio *gen_audio_create(const uint8_t *rom, uint32_t length, uint8_t *ram,
                           int pal, GenPcm sink, void *user) {
    if (!rom || !ram || !length) return nullptr;
    return new (std::nothrow) GenAudio(rom, length, ram, pal, sink, user);
}

void gen_audio_destroy(GenAudio *a) { delete a; }
GenAudioStats gen_audio_stats(const GenAudio *a) { return a->stats; }
void gen_audio_vblank(GenAudio *a, int accelerated) {
    a->irq = 228 | (accelerated && !a->reset ? irq_bus_pause : 0);
}

uint32_t gen_audio_irq_ticks(const GenAudio *a) { return a->irq & ~irq_bus_pause; }
void gen_audio_mute(GenAudio *a, int muted) {
    if (a->muted && !muted) a->mixer = {};
    a->muted = muted != 0;
}

uint32_t gen_audio_advance(GenAudio *a, uint32_t clocks) {
    uint64_t before = a->stats.bank_reads;
    uint64_t total = uint64_t(a->remainder) + clocks;
    a->remainder = total % 15;
    for (uint64_t n = total / 15; n; --n) a->tick();
    return uint32_t(a->stats.bank_reads - before);
}

uint8_t gen_audio_read(GenAudio *a, uint32_t addr) {
    if (addr == 0xa11100) return !a->requested || a->reset;
    if (addr == 0xa11200) return !a->reset;
    if ((addr >> 16) == 0xa0 && a->requested) return a->read(addr & 0x7fff);
    return 255;
}

void gen_audio_write(GenAudio *a, uint32_t addr, uint8_t value) {
    if (addr == 0xa11100) a->requested = value & 1;
    else if (addr == 0xa11200) a->set_reset(!(value & 1));
    else if ((addr >> 16) == 0xa0 && a->requested) a->write(addr & 0x7fff, value);
    else if ((addr & 0xfffff9) == 0xc00011) a->write(0x7f11, value);
}

// Pointer-free board image. Keep the output filter in a separate block
// so a muted run can compare the actual chips independently of the mix.
uint32_t gen_audio_state(GenAudio *a, void *data, uint32_t size, int load) {
    std::vector<uint8_t> fm;
    ymfm::ymfm_saved_state writer(fm, true);
    a->fm.save_restore(writer);
    struct Field { void *p; size_t n; };
#define FIELD(name) { &a->name, sizeof a->name }
    Field fields[] = {
        FIELD(cpu), FIELD(pins), FIELD(zram), FIELD(bank), FIELD(irq), FIELD(waits),
        FIELD(remainder), FIELD(phase), FIELD(requested), FIELD(reset), FIELD(now),
        FIELD(busy), FIELD(timer), FIELD(next_fm), FIELD(next_psg), FIELD(reg),
        FIELD(psg), FIELD(tone), FIELD(stats), { fm.data(), fm.size() }
    };
#undef FIELD
    uint32_t bytes = 0;
    for (auto f : fields) bytes += uint32_t(f.n);
    if (!data) return bytes;
    if (size != bytes) return 0;
    auto p = static_cast<uint8_t *>(data);
    for (auto f : fields) {
        if (load) std::memcpy(f.p, p, f.n);
        else std::memcpy(p, f.p, f.n);
        p += f.n;
    }
    if (load) {
        ymfm::ymfm_saved_state reader(fm, false);
        a->fm.save_restore(reader);
    }
    return bytes;
}

void gen_audio_mix_state(GenAudio *a, int64_t state[4], int load) {
    static_assert(sizeof(Mixer) == 4 * sizeof(int64_t));
    if (load) std::memcpy(&a->mixer, state, sizeof(Mixer));
    else std::memcpy(state, &a->mixer, sizeof(Mixer));
}

// Version 1 stored a bipolar PSG sum and the last unfiltered FM sample.
// It has no low-pass history. Seed the filters from the restored pins,
// keeping the existing DC estimate for the FM side of the mix.
void gen_audio_load_legacy_mix(GenAudio *a, const int64_t state[4]) {
    a->tone = a->psg.levels();
    int p = a->psg_level(a->tone);
    a->mixer.psg = {p * 256, p * 256};
    for (int i = 0; i < 2; ++i) {
        int sample = int16_t(state[i+2]) * 256;
        a->mixer.fm[i] = {sample, sample};
        a->mixer.dc[i] = (int16_t(state[i] / 512) + p) * 512;
    }
}
