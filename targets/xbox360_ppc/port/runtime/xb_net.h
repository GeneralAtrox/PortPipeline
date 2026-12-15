#pragma once
#include "xb.h"

void xb_save_dir(char *out, unsigned room);
void xb_net_init(void);
int xb_net_enabled(void);
int xb_profile_id(u64 id);
void xb_net_ui_open(void);
#ifdef XB_NET_TEST
void xb_net_test(u32 frame);
#endif
void xb_net_tick(void);
void xb_net_shutdown(void);
int xb_net_import(unsigned ord, const TcArgs *a, u64 *result);
void xb_net_closed(u32 token);

/* xb_imports.c owns the guest token and listener tables. */
void *xb_net_event(u32 token);
u32 xb_net_token(void *event);
u32 xb_net_close(u32 token);
void xb_net_notify(u32 id, u32 value);
void xb_net_task(u32 callback, u32 message, u32 output);
