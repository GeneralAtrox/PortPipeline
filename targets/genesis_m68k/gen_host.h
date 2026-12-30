#ifndef GEN_HOST_H
#define GEN_HOST_H
#include <stdint.h>
#include "gen_rate.h"
void gen_set_sim_hz(unsigned hz);

/* The evidence --version gives (console.h: exactly one line a count). Only a build that links no add-on can say zero. */
#define GEN_TEXT_(x) #x
#define GEN_TEXT(x) GEN_TEXT_(x)
#ifdef GEN_NATIVE_C /* a package is compiled in (gen_native_c.py) */
extern const uint8_t gen_native_digest[32];
void gen_native_report(void);
#define GEN_NATIVE_DIGEST gen_native_digest
#define GEN_NATIVE_LINE "\nnative_c: " GEN_TEXT(GEN_NATIVE_C)
#else
#define GEN_NATIVE_DIGEST NULL
#define GEN_NATIVE_LINE ""
#endif
#ifdef GEN_NO_HOOKS
#define GEN_COUNTS "\nhook_count: 0\npatch_count: 0" GEN_NATIVE_LINE
#else
#define GEN_COUNTS GEN_NATIVE_LINE
#endif

int genesis_run(int argc, char **argv);
int genesis_begin(void);
int genesis_render(void);
unsigned genesis_restored(void);
void genesis_trace(uint64_t irq, uint64_t fm, uint64_t dac, uint64_t bank);
int genesis_open(uint8_t *ram);
const char *genesis_save_dir(void);
int genesis_temporary_save(void);
unsigned genesis_pad(int high);
void genesis_sample(int16_t left, int16_t right);
void genesis_frame(const uint32_t *pixels, unsigned stride, unsigned width, unsigned height, unsigned frame);
#endif
