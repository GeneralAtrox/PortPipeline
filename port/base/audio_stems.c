/* Per-source mixer controls. Only explicit CLI changes go back to play settings.
 * The host leaves the settings file unset for scripted runs and --settings none. */
#include "audio_stems.h"
#include "base.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

typedef struct Stem {
    char id[48], label[96];
    int group, muted, save;
    float gain;
} Stem;
static Stem stems[128];
static const char *const groups[] = {"basic", "advanced", "debug"};
static int count, disabled, active, listing;
/* One atomic word shared with pull mixers. Low bits hold handle + 1.
 * Never change Stem fields, including the CLI persistence flags, for Solo. */
enum { LIVE_READ = 256 };
static volatile LONG preview;

static int find(const char *id, size_t n)
{
    for (int i = 0; i < count; ++i)
        if (strlen(stems[i].id) == n && !strncmp(stems[i].id, id, n)) return i;
    return -1;
}

int audio_stem_register(const char *id, const char *label, int group)
{
    if (!id || !*id || !label || !*label || count == (int)(sizeof stems / sizeof stems[0]) ||
        group < 0 || group >= (int)(sizeof groups / sizeof groups[0]) ||
        strlen(id) >= sizeof stems[0].id || strlen(label) >= sizeof stems[0].label ||
        strspn(id, "abcdefghijklmnopqrstuvwxyz0123456789_.-") != strlen(id) || find(id, strlen(id)) >= 0)
        return -1;
    Stem *s = &stems[count];
    memcpy(s->id, id, strlen(id) + 1);
    memcpy(s->label, label, strlen(label) + 1);
    s->group = group;
    s->gain = 1;
    s->muted = s->save = 0;
    return count++;
}

void audio_stems_begin(void)
{
    audio_stem_solo(-1);
    count = disabled = active = listing = 0;
    audio_stem_register("master", "Master", AUDIO_BASIC);
    audio_stem_register("music", "Music", AUDIO_BASIC);
    audio_stem_register("sfx", "Sound effects", AUDIO_BASIC);
    audio_stem_register("voices", "Voices", AUDIO_BASIC);
}

static int assign(Stem *s, const char *value, int saved)
{
    if (!value || !*value) return 0;
    if (!strcmp(value, "mute")) s->muted = 1;
    else {
        char *end;
        double g = strtod(value, &end);
        if (*end || !isfinite(g) || strspn(value, "+-0123456789.eE") != strlen(value)) return 0;
        s->gain = (float)(g < 0 ? 0 : g > 2 ? 2 : g);
        s->muted = 0;
    }
    s->save = !saved;
    active = 0;
    for (int i = 0; i < count; ++i)
        if (stems[i].muted || stems[i].gain != 1) { active = !disabled; break; }
    return 1;
}

int audio_stems_option(const char *arg, const char *value)
{
    if (!strcmp(arg, "--list-audio-stems")) return listing = 1;
    if (!strcmp(arg, "--addons") && value && !strcmp(value, "off")) {
        disabled = 1;
        active = 0;
        return 0; /* also let the add-on registry see it */
    }
    int saved = !strncmp(arg, "--audio.stem.", 13);
    if (!saved && strcmp(arg, "--audio-stem")) return 0;
    const char *id = saved ? arg + 13 : value ? value : "";
    size_t n = saved ? strlen(id) : strcspn(id, "=");
    int index = find(id, n);
    if (index >= 0 && assign(&stems[index], saved ? value : id[n] ? id + n + 1 : NULL, saved)) return 2;
    if (saved) return 2; /* stale or malformed settings must not prevent boot */
    fprintf(stderr, "Invalid --audio-stem %s (expected id=gain or id=mute)\n", id);
    return -1;
}

void audio_stem_solo(int handle)
{
    int valid = !disabled && handle >= 0 && handle < count && stems[handle].group != AUDIO_DEBUG;
    InterlockedExchange(&preview, valid ? handle + 1 : 0);
}

int audio_stem_preview(void) { return (ReadAcquire(&preview) & (LIVE_READ - 1)) - 1; }
int audio_stem_preview_ready(void) { return (ReadAcquire(&preview) & LIVE_READ) != 0; }
int audio_stems_active(void) { return active || ReadAcquire(&preview); }

float audio_stem_gain(int handle)
{
    LONG state = ReadAcquire(&preview);
    if ((!active && !state) || handle < 0 || handle >= count) return 1;
    const Stem *s = &stems[handle];
    if (state) {
        int selected = (state & (LIVE_READ - 1)) - 1;
        if (handle == selected && !(state & LIVE_READ))
            InterlockedCompareExchange(&preview, state | LIVE_READ, state);
        /* A source passes through master, a basic bus and possibly an
         * advanced channel. Gate siblings only, keeping the route open.
         * Master auditions the existing mix with master unmuted. */
        if (selected != AUDIO_MASTER && handle != AUDIO_MASTER &&
            handle != selected && s->group == stems[selected].group) return 0;
        if (handle == AUDIO_MASTER || (selected != AUDIO_MASTER && s->group != AUDIO_DEBUG))
            return s->gain > 0 ? s->gain : 1;
    }
    return s->muted ? 0 : s->gain;
}

const char *audio_stem_info(int i, const char **label, int *percent, int *muted, int *group)
{
    if (i < 0 || i >= count || disabled) return NULL;
    const Stem *s = &stems[i];
    *label = s->label;
    *percent = (int)(100 * s->gain + 0.5f);
    *muted = s->muted;
    *group = s->group;
    return s->id;
}

static void label_json(const char *label)
{
    for (const unsigned char *p = (const unsigned char *)label; *p; ++p) {
        if (*p < 32) printf("\\u%04x", (unsigned)*p);
        else {
            if (*p == '"' || *p == '\\') putchar('\\');
            putchar(*p);
        }
    }
}

int audio_stems_finish(void)
{
    if (listing) printf("{\"version\":1,\"stems\":[");
    for (int i = 0; i < count; ++i) {
        Stem *s = &stems[i];
        if (listing) {
            printf("%s{\"id\":\"%s\",\"label\":\"", i ? "," : "", s->id);
            label_json(s->label);
            printf("\",\"group\":\"%s\",\"gain\":%.9g,\"muted\":%s}",
                   groups[s->group], s->gain, s->muted ? "true" : "false");
        } else if (s->save && !disabled) {
            char key[64], value[32];
            snprintf(key, sizeof key, "audio.stem.%s", s->id);
            snprintf(value, sizeof value, "%.9g", s->gain);
            port_setting_set(key, s->muted ? "mute" : value);
        }
    }
    if (listing) puts("]}");
    return listing;
}
