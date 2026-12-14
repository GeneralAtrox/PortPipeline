#pragma once
#include "n64.h"
void state_register(void);
int recover_sm64_state(void);
void state_reset_host(void);
void rewind_register(void);
void *snapshot(size_t *bytes);
int restore_snapshot(void *token);
void release_snapshot(void *token);
u64 machine_hash(void);
void net_register(void);
int net_input(u32 local_pads[4],u32 local_connected);
int net_local_save(void);
void net_close(void);
