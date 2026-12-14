#ifndef GEN_HOST_H
#define GEN_HOST_H
#include <stdint.h>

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
