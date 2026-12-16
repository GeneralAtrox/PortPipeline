/* Native vblank export. All hooks run on the guest timeline, before device pacing.
 * Nearest existing: frame_capture.h records one presented frame without a VI timeline. */
#ifndef PORT_QA_EXPORT_H
#define PORT_QA_EXPORT_H
#include "base.h"
#include "qa_export_common.h"

extern int qa_export_on, qa_audio_on;
void qa_clock_epoch(void); /* fixed clock, midnight UTC on 2000-01-01 */
int qa_export_option(const char *key, const char *value); /* argv consumed, -1 on error */
int qa_export_begin(unsigned console, const char *id, const u8 *ram, u32 bytes, const u8 *ip);
void qa_export_pcm(const s16 *stereo, u32 frames, u32 rate);
void qa_export_vblank(void);
int qa_export_end(int code);

/* Renderers with explicit lists report their boundaries on the requested
 * vblank. Other renderers group draws by target, shader and blend state. */
void qa_gpu_list(const char *kind);
int qa_gpu_begin(const char *dir, u32 frame);
int qa_gpu_draw(void);
int qa_gpu_finish(const char *dir, u32 frame, int png, int passes);
#endif
