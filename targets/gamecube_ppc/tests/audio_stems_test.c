/* Registry and parser checks without the disc, host settings or audio device. */
#include <assert.h>
#include <string.h>
#include "base.h"
#include "audio_stems.h"

static unsigned writes;

void port_setting_set(const char *key, const char *value)
{
    assert(!strcmp(key, "audio.stem.music") && !strcmp(value, "0.25"));
    ++writes;
}

static int option(const char *v) { return audio_stems_option("--audio-stem", v); }

int main(void)
{
    audio_stems_begin();
    assert(!audio_stems_active());
    assert(audio_stem_register("master", "Duplicate", AUDIO_ADVANCED) == -1);
    assert(audio_stem_register("bad=id", "Bad", AUDIO_ADVANCED) == -1);
    assert(audio_stem_register("bad", "Bad", -1) == -1);
    assert(audio_stems_option("--other", "music=0") == 0);
    assert(option(NULL) == -1 && option("music") == -1 && option("music=") == -1);
    assert(option("unknown=mute") == -1 && option("music=1.1x") == -1);
    assert(option("master=NaN") == -1 && option("voices=inf") == -1);
    assert(!audio_stems_active());
    assert(audio_stems_option("--audio.stem.old", "0") == 2);
    assert(audio_stems_option("--audio.stem.music", "mute") == 2);
    assert(audio_stems_active() && audio_stem_gain(AUDIO_MUSIC) == 0);
    assert(!audio_stems_finish() && !writes);
    assert(option("music=1") == 2 && !audio_stems_active());
    assert(option("music=0.25") == 2 && audio_stem_gain(AUDIO_MUSIC) == 0.25f);
    assert(!audio_stems_finish() && writes == 1);
    assert(audio_stems_option("--addons", "off") == 0);
    assert(!audio_stems_active() && audio_stem_gain(AUDIO_MUSIC) == 1);
    assert(option("master=mute") == 2 && !audio_stems_active());

    audio_stems_begin();
    int bus = audio_stem_register("musyx_test", "Test \"bus\"\n", AUDIO_ADVANCED);
    assert(bus >= 4 && !audio_stems_active());
    assert(option("musyx_test=12") == 2 && audio_stem_gain(bus) == 2);
    assert(option("sfx=-0.1") == 2 && audio_stem_gain(AUDIO_SFX) == 0);
    assert(option("voices=mute") == 2 && audio_stem_gain(AUDIO_VOICES) == 0);
    assert(audio_stems_option("--list-audio-stems", NULL) == 1);
    assert(audio_stems_finish() && writes == 1);
    return 0;
}
