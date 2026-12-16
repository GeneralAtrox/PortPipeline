/* renderdoc_cap.c: headless RenderDoc captures of chosen frames (--rdc-frames F[,F2...], --rdc-dir DIR), any console.
 * A headless run has no swap chain, so RenderDoc cannot find frames by itself; the base brackets presented frame F
 * (the F-th present_show) with StartFrameCapture/EndFrameCapture on its own device and writes DIR\frame_NNNNN.rdc.
 * Off (no --rdc-frames) nothing is loaded and each hook is one test. */
#ifndef PORT_RENDERDOC_CAP_H
#define PORT_RENDERDOC_CAP_H
#include "base.h"

#ifdef __cplusplus
extern "C" {
#endif

int rdc_option(const char *arg, const char *value); /* --rdc-frames, --rdc-dir: 2 when taken, 0 otherwise */
void rdc_pre_device_init(void);                     /* before the device is made: loads renderdoc.dll when armed */
void rdc_post_device_init(void *d3d11_device);      /* the device made: starts frame 1 when it is wanted */
void rdc_frame_end(void);                           /* at each presented frame's end: ends and starts captures */
int rdc_is_capturing(void);

#ifdef __cplusplus
}
#endif
#endif
