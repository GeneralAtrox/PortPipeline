#ifndef XBP_LOCAL_H
#define XBP_LOCAL_H
#include "xbp.h"
#include "console.h"

/* A title can adapt the local sample before it goes on the wire. Online
 * callbacks get no CPU and must never modify guest state. Presentation is
 * local too. Draw selection runs before host submission, outside queries. */
typedef struct XbpLocal {
    void (*input)(XbCpu *offline, HostPad *pad, s8 online_motion[2]);
    const PortMenuItem *menu;
    unsigned count;
    void (*pick)(int tag, int index);
    int (*hide_draw)(float *offset_x); /* host-only pass selection and optional HUD offset in guest pixels */
    void (*overlay)(void);
    /* A second layer for a menu add-on over the title's own adapter: screen_input runs after input (with the CPU
     * offline, without online), screen_overlay draws after overlay. While modal the screen holds the pads. */
    void (*screen_input)(XbCpu *offline, HostPad *pad, s8 online_motion[2]);
    void (*screen_overlay)(void);
    int modal;
    int seat_view; /* a draw filter has been set since the room began: this seat's back buffer is its own */
} XbpLocal;
extern XbpLocal xbp_local;
void xbp_local_overlay(void); /* overlay, then screen_overlay */
void xbp_local_sprite(void *view, void *blend, float x, float y, float w, float h);
#endif
