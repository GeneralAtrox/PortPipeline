#ifndef PORT_AUDIO_STEMS_H
#define PORT_AUDIO_STEMS_H
#ifdef __cplusplus
extern "C" {
#endif

/* Startup only. Register before parsing settings and CLI in that order.
 * Handles remain valid until the next begin. */
/* Debug stems remain addressable by CLI and settings, outside the player mixer. */
enum { AUDIO_BASIC, AUDIO_ADVANCED, AUDIO_DEBUG };
enum { AUDIO_MASTER, AUDIO_MUSIC, AUDIO_SFX, AUDIO_VOICES };
void audio_stems_begin(void);
int audio_stem_register(const char *id, const char *label, int group); /* handle or -1 */
int audio_stems_option(const char *arg, const char *value); /* consumed, -1 on error */
int audio_stems_finish(void); /* 1 if the schema was printed, exit before boot */
int audio_stems_active(void);
/* Temporary routing for mixers that read gains live. -1 ends preview.
 * Keep the overlay muted until the mixer actually reads the selected bus. */
void audio_stem_solo(int handle);
int audio_stem_preview(void);
int audio_stem_preview_ready(void);
/* Snapshot for the host mixer. Edits take effect at the next start. */
const char *audio_stem_info(int i, const char **label, int *percent, int *muted, int *group);
float audio_stem_gain(int handle); /* unity when bypassed, zero for mute */

#ifdef __cplusplus
}
#endif
#endif
