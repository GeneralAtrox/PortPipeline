#ifndef XBP_LOCAL_H
#define XBP_LOCAL_H
#include "xbp.h"
#include "console.h"

/* A title can adapt the local sample before it goes on the wire. Online
 * callbacks get no CPU and must never modify guest state. Presentation is
 * local too, after resolving the back buffer and before the host shows it. */
typedef struct XbpLocal {
    void (*input)(XbCpu *offline, HostPad *pad, s8 online_motion[2]);
    const PortMenuItem *menu;
    unsigned count;
    void (*pick)(int tag, int index);
    void (*blit)(void);
    void (*overlay)(void);
} XbpLocal;
extern XbpLocal xbp_local;
void xbp_local_sprite(void *view, void *blend, float x, float y, float w, float h);
#endif
