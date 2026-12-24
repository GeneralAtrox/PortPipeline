/* gen_fcap.c: what a scene dump records of the Mega Drive. */
#ifndef GEN_FCAP_H
#define GEN_FCAP_H
#include "frame_capture.h"
void gen_fcap_frame(const u32 *picture, u32 width, u32 height); /* the finished frame, 0x00RRGGBB; while g_fcap_on */
void gen_telemetry_begin(void);
u32 gen_host_audio(u32 *late); /* gen_host.c: the device's gaps; late: ticks whose sound came late */
#endif
