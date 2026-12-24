/* scene_redact.c: what may leave this PC in a scene dump's bundle (scene_bundle.c). A bundle is made to be sent to
 * someone, so a key, a settings file with secrets or a piece of a game's disc never gets in, whoever asks, and the text in
 * it names neither the player nor the PC. */
#ifndef SCENE_REDACT_H
#define SCENE_REDACT_H
#include "base.h"
#ifdef __cplusplus
extern "C" {
#endif
/* 0: this file never goes in a bundle, by its name (keys, credentials, disc images, programs, raw memory).
 * zip_write.c asks for every entry and every file it reads. */
int scene_redact_allow_path(const char *path);
/* A copy of n bytes of text, malloc'd and ended: the user's folder and name -> <USER>, the PC's name -> <PC>, a token's
 * or a password's value -> <REDACTED>. JSON stays JSON. out_n may be NULL. NULL: no memory. */
char *scene_redact_text(const char *text, size_t n, u32 *out_n);
/* A log ready for the bundle, malloc'd: whole up to cap bytes, else its head, every line that names a fault or a long
 * tick, and its tail, with what was left out said between. *cut: the bytes left out. NULL if it cannot be read. */
char *scene_redact_log(const char *path, u32 cap, u32 *out_n, u32 *cut);
/* A settings or context file, scrubbed; NULL if refused or missing. */
char *scene_redact_file(const char *path, u32 max, u32 *out_n);
#ifdef __cplusplus
}
#endif
#endif
