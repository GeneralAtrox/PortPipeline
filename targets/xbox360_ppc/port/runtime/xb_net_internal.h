#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <bcrypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xb_net.h"
#include "np_match.h"
#include "np_lobby.h"
#include "netplay_chan.h"
#include "np_discover.h"

#define XB_NP_PORT 27840
#define XB_INVITE 0x02000002u
#define XB_OFFLINE_ID 0xe000000000000001ull
#define XB_INFO 60
#define XB_QOS_MAX 1024
#define XB_COUNT(x) (sizeof(x)/sizeof((x)[0]))
static inline u8 *guest(u32 p) { return tc_base + tc_port_address(p); }
static inline int valid(u32 p, u32 n) { return p && xb_mem_readable(tc_port_address(p), n); }
static inline u32 arg(const TcArgs *a, unsigned i) { return (u32)(i < 8 ? a->r[i] : a->s[i-8]); }

/* Fixed wire records. All guest data is big endian and pointer-free.
 * The v2-only payload size is a native little-endian word. */
typedef struct {
    u8 info[XB_INFO], owner[8], slots[16], contexts[16][8], properties[16][24];
    u8 nctx, nprop;
} XbRoom;
typedef struct {
    XbRoom room;
    u8 kid[8], qos[XB_QOS_MAX];
    u16 size;
    u8 listening;
} XbAdvert;

extern SRWLOCK xb_room_lock;
extern XbAdvert xb_host, xb_remote;
extern u32 xb_ip, xb_title;
extern u64 xb_online_id;
#define XB_DIR_IP 0x7ff40100u
#define XB_HOST_IP 0x7ff40001u
u64 xb_hash(const char *text);
int xb_directory_get(u32 ip, NpMatchRoom *room, XbAdvert *ad, int *ms);
void xb_directory_tick(const char *game, const u8 *digest);
void xb_directory_stop(void);
int xb_advert_reply(void *packet, int len);
int xb_connect_async(u32 ip, const u8 *kid);
int xb_qos_remote(u32 ip, const u8 *kid, XbAdvert *ad);
void xb_disconnect(int host);
void xb_enum_closed(u32 token);
void xb_tunnel_prepare(u32 ip);
u32 xb_tunnel_ip(u32 ip);
void xb_flush_send(const struct sockaddr_in *addr);
void xb_tunnel_flush(const struct sockaddr_in *addr);
u32 xb_live_request(u32 msg, u32 p, u32 len);
u32 xb_search(u32 msg, u32 p);
void xb_address(u32 p, u32 ip);
int xb_key(u32 kid, u32 key, int live);
int xb_session(unsigned ord, const TcArgs *a, u64 *result);
void xb_invite(const XbRoom *room);
int xb_rooms_init(void);
void xb_rooms_tick(void);
void xb_rooms_shutdown(void);
int xb_find_rooms(XbRoom *rooms, int capacity, u32 *fallback);
u32 xb_probe(unsigned ord, const TcArgs *a);
void xb_probe_stop(void);
int xb_probe_start(void);
int xb_sockets(unsigned ord, const TcArgs *a, u64 *result);
int xb_local_endpoint(u16 port, int type, struct sockaddr_in *out);
int xb_route(SOCKET s, struct sockaddr_in *addr);
void xb_unroute(struct sockaddr_in *addr);
void xb_tunnel_set(NpSession *session);
void xb_tunnel_tick(u32 tick);
void xb_tunnel_receive(void *ctx, u32 tick, u8 channel, u16 kind, const void *data, u32 size);
