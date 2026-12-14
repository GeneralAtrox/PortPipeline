#ifndef DC_REWIND_MEMORY_H
#define DC_REWIND_MEMORY_H
#include "port.h"

typedef struct DcMemory DcMemory;
DcMemory *dc_memory_capture(const DcMemory *last, u32 *delta);
u32 dc_memory_bytes(void);
void dc_memory_restore(const DcMemory *m);
void dc_memory_release(DcMemory *m);
u8 *dc_rf_stack(u32 i);
enum { DC_P4_BLOCKS = 9 };
void *dc_p4_block(u32 index);
void *dc_utlb_array(u32 index);
u32 *dc_ta_words(u32 slot, u32 need);
#endif
