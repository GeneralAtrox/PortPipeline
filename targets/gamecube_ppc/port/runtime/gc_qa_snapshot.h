/* Capture GX between consecutive VI retraces, including display-list contents. */
#ifndef GC_QA_SNAPSHOT_H
#define GC_QA_SNAPSHOT_H
#include "gc.h"
extern int gc_snapshot_on, gc_snapshot_pending;
int gc_snapshot_option(const char *key, const char *value);
int gc_snapshot_init(void);
void gc_snapshot_cmd(const u8 *data, u32 size);
void gc_snapshot_mem(const u8 *data, u32 size);
void gc_snapshot_vblank(void);
int gc_snapshot_close(void);
#endif
