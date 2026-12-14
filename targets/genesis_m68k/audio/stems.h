/* Sound drivers can borrow any channel for effects. The generic board exposes
 * physical controls, with the three shared categories mapped by sound source. */
#include "audio.h"
#include "audio_stems.h"

static int fm_bus, psg_bus, dac_bus, fm_channel[6], psg_channel[4];

static void register_genesis_stems(void)
{
    audio_stems_begin();
    fm_bus = audio_stem_register("fm", "FM (Music bus)", AUDIO_DEBUG);
    psg_bus = audio_stem_register("psg", "PSG (Sound effects bus)", AUDIO_DEBUG);
    dac_bus = audio_stem_register("dac", "DAC samples (Voices bus)", AUDIO_DEBUG);
    for (int i = 0; i < 6; i++) {
        char id[] = "fm1", label[] = "FM channel 1";
        id[2] = label[11] = (char)('1' + i);
        fm_channel[i] = audio_stem_register(id, label, AUDIO_DEBUG);
    }
    for (int i = 0; i < 3; i++) {
        char id[] = "psg1", label[] = "PSG tone 1";
        id[3] = label[9] = (char)('1' + i);
        psg_channel[i] = audio_stem_register(id, label, AUDIO_DEBUG);
    }
    psg_channel[3] = audio_stem_register("psg_noise", "PSG noise", AUDIO_DEBUG);
}

static void configure_genesis_stems(void)
{
    GenStemMix mix;
    if (!audio_stems_active()) { gen_audio_configure(NULL); return; }
    float fm = audio_stem_gain(AUDIO_MUSIC) * audio_stem_gain(fm_bus);
    float psg = audio_stem_gain(AUDIO_SFX) * audio_stem_gain(psg_bus);
    mix.master = audio_stem_gain(AUDIO_MASTER);
    mix.dac = audio_stem_gain(AUDIO_VOICES) * audio_stem_gain(dac_bus);
    for (int i = 0; i < 6; i++) mix.fm[i] = fm * audio_stem_gain(fm_channel[i]);
    for (int i = 0; i < 4; i++) mix.psg[i] = psg * audio_stem_gain(psg_channel[i]);
    gen_audio_configure(&mix);
}
