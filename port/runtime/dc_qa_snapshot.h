/* Dreamcast QASNAP01. GPU region i (zero based) is vblank base+i+1.
 * GPU0 = PvrState, FIFO = complete DCTA v2 stream(s) in submission order.
 * AUD0 = AICA registers then 64 Eg records. PADS = PORTREC1, relative blanks. */
#ifndef DC_QA_SNAPSHOT_H
#define DC_QA_SNAPSHOT_H
#include "port.h"
extern int dc_snapshot_requested;
int dc_snapshot_option(const char *key, const char *value);
int dc_snapshot_init(const u8 *ip);
void dc_snapshot_patch(u32 address, u32 bytes);
void dc_snapshot_before_mix(void);
void dc_snapshot_vblank(u32 vb);
int dc_snapshot_done(void);
void dc_snapshot_arm(u32 out[17]);
void dc_snapshot_envelopes(void *out);
void dc_snapshot_spin(u32 pc, u32 pr);
#endif
