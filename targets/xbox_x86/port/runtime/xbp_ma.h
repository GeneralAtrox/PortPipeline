#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <string.h>
#include "xbp.h"
#include "netplay_chan.h"
#include "np_match.h"
#include "np_lobby.h"

#define XB_COUNT(a) (sizeof(a)/sizeof((a)[0]))
#define XB_HOST_IP 0x7ff40001u
#define MA_GAME "mechassault-xbox"
#define MA_PORT 29730
#define MA_OWNER 0x4d414e50u
#define MA_SHA "7222e438b256c94f5997aca8e50ce191cc8501ec08517a0b9a0400b7f77e5bce"
typedef struct {
    u8 kid[8], key[16], addr[36], qos[64];
    u8 values[352];
    u32 qos_size, used, max, count;
    struct { u32 id, lo, hi; } attr[32];
} MaAdvert;
typedef struct { MaAdvert ad; NpMatchRoom match; u32 serial; int ms, valid; } MaRow;
extern MaAdvert ma_host;
extern MaRow ma_rows[NP_MATCH_ROOMS];
extern int ma_count;
extern char ma_name[16];
extern u32 xb_ip;
extern u8 ma_digest[NET_DIGEST];

static inline void ma_read(void *out, u32 addr, u32 n)
{
    for (u32 i = 0; i < n; i++) ((u8 *)out)[i] = (u8)rd8(addr+i);
}
static inline void ma_write(u32 addr, const void *src, u32 n)
{
    for (u32 i = 0; i < n; i++) wr8(addr+i, ((const u8 *)src)[i]);
}
static inline void ma_zero(u32 addr, u32 n)
{
    for (u32 i = 0; i < n; i++) wr8(addr+i, 0);
}
void ma_addr(u8 *out, u32 ip);
int ma_publish(void);
void ma_refresh(void);
void ma_listing(char name[33]);
int ma_directory_ad(MaRow *r, u64 nonce);
int ma_select(u32 ip, const u8 *kid);
void ma_leave(void);
void ma_poll(void);
void ma_stop(void);
int ma_init(void);
void ma_scan(void);
void ma_broadcast(const char *buf, u32 size);
void ma_link_receive(const void *buf, u32 size, u32 ip);
void ma_link_close(void);
int ma_scanned(void);
int ma_active(void);
void ma_sockets_close(void);
u32 ma_socket_call(u32 fn, const u32 *a);
int xb_local_endpoint(u16 port, int type, struct sockaddr_in *addr);
u16 ma_guest_port(u16 local);
void xb_tunnel_prepare(u32 ip);
void xb_tunnel_set(NpSession *session);
void xb_tunnel_tick(u32 tick);
void xb_tunnel_flush(const struct sockaddr_in *addr);
void xb_tunnel_receive(void *,u32,u8,u16,const void *,u32);
int xb_route(SOCKET s, struct sockaddr_in *addr);
void xb_unroute(struct sockaddr_in *addr);
u32 ma_live_call(u32 fn, const u32 *a);
void ma_live_reset(void);
