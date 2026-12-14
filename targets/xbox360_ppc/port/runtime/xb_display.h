/* Immutable for the lifetime of the guest. Display settings belong to the host. */
#ifndef XB_DISPLAY_H
#define XB_DISPLAY_H

typedef struct XbDisplay {
    unsigned width, height, multiple;
    int aspect;
} XbDisplay;

#ifdef XB_GPU_REPLAY
/* Captured draws already use host coordinates. */
static const XbDisplay xb_display = {0};
#else
extern XbDisplay xb_display;
int xb_display_option(const char *arg, const char *value);
int xb_display_register(void);
const PortMenuItem *xb_display_menu(unsigned *count);
#endif
#endif
