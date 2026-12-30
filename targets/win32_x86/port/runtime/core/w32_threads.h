#ifndef W32_THREADS_H
#define W32_THREADS_H
#include "w32.h"
extern WThread threads[17];
extern WHandle handles[512];
void w_retire(void);
u32 w_start(const u32 *a);
int w_timer_ready(void);
void w_timer_run(void);
void w_wait(void);
#endif
