/* Xbox display add-ons. Guest surface dimensions and D3D8 state never change.
 * The standalone GPU host can request the same transforms on a recorded draw stream. */
#ifndef XBP_DISPLAY_H
#define XBP_DISPLAY_H
#include "xbp.h"
typedef struct XbpDisplay {
    u32 width, height, scale, samples;
    int render, horplus, native_wide, integer_centers;
    int title_view; /* the title draws for the frame's own shape now (xbp_d3d_title_view) */
} XbpDisplay;
extern XbpDisplay xbp_display;
int xbp_display_option(const char *key, const char *value);
#ifndef XBP_GPU_REPLAY
void xbp_display_register(void);
void xbp_bundled_register(void);
extern char xbp_disc_digest[65];
#endif
#endif
