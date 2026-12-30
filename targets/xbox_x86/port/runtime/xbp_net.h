#ifndef XBP_NET_H
#define XBP_NET_H
#include "base.h"
int xbp_net_option(const char *arg, const char *value);
int xbp_net_init(void);
void xbp_net_shutdown(void);
void xbp_net_poll(void);
int xbp_net_active(void);
int xbp_net_doubled(void); /* negotiated mode for the lifetime of an active room */
int xbp_net_seat(void);
int xbp_net_catching_up(void);
void xbp_net_pace(u32 blanks);
void xbp_net_motion(u32 seat, s8 motion[2]);
u32 xbp_net_pads(HostPad *pads);
void xbp_net_right(u32 seat, s8 *x, s8 *y);
void xbp_net_restart(int online);
int xbp_net_disk(const char *profile);
void xbp_net_clock(void);
void xbp_net_boundary(void);
void xbp_state_network(void);
#endif
