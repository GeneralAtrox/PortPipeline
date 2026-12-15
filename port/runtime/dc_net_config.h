#pragma once
#include "base.h"
#include "netplay.h"
/* The parts of dc_net.c that set a room up. */
int dc_net_digests(NpConfig *config);                  /* game, code and add-on digests: 0 on failure */
void dc_net_test_options(NpConfig *config, u32 *plant); /* headless --net-plant, --net-lag, --net-jitter */
void dc_net_clean_extra(void);                          /* after the first blank is restored */
