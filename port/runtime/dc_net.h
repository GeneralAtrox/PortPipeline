#pragma once
#include "base.h"
void dc_net_init(void);
void dc_net_shutdown(void);
/* Outside a room: re-read the seats and the add-on digest after an add-on changed (port_addon_set). */
void dc_net_refresh_config(void);
int dc_net_poll(void);
int dc_net_direct(void);
int dc_net_silent(void);
int dc_net_pads(HostPad pads[HOST_PADS], u32 *mask);
void dc_pad_right_stick(u32 player, s8 *x, s8 *y);
void dc_net_advance(void);
u64 dc_net_hash(void);
void *dc_net_capture(void *ctx, u32 tick, size_t *bytes);
int dc_net_restore(void *ctx, void *token);
void dc_net_release(void *ctx, void *token);
void dc_net_remember(u32 tick);
u32 dc_net_recover_prefix(u32 prefix);
void dc_net_forget(void);
void dc_net_reset_talks(void);
