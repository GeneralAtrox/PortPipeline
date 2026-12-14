/* Link with xb_main.c /DXB_NET_TEST and xb_net_overlay.cpp in place of
 * netplay_ui.obj. Run two headless copies with XB_NETPLAY=1 and separate
 * XB_SAVE_DIRs, XB_NET_TEST_ROLE=host then guest. This injects import calls,
 * it does not assert that the game's own UI reached a lobby. */
#include "xb_net_internal.h"
extern int xb_test_select_room(void);
static u32 base, listener, session, event;
static int host, joined;
static u32 udp, tcp, stream;
#define CHECK(test) do { if (!(test)) { port_log("NETTEST FAIL line %d: %s\n",__LINE__,#test); port_exit("net test",2); } } while (0)
#define CALL(ord,...) invoke((ord),(const u32[16]){__VA_ARGS__})

static u32 invoke(u16 ord, const u32 *args)
{
    XbImp imp = {0,0,ord};
    TcArgs a = {0};
    u64 result = 0;
    f64 f = 0;
    while (imp.lib < xb_lib_count && xb_lib_name[imp.lib][1] == 'b') ++imp.lib;
    CHECK(imp.lib < xb_lib_count);
    for (int i = 0; i < 8; ++i) a.r[i] = args[i], a.s[i] = args[i+8];
    CHECK(xb_import_call(&imp,&a,&result,&f));
    return (u32)result;
}

static void identity(void)
{
    u32 p = base;
    CHECK(!CALL(522,0,1,p) && rd64(p) == XB_OFFLINE_ID);
    CHECK(!CALL(522,0,2,p) && rd64(p) == xb_online_id);
    CHECK(!CALL(551,0,1,p) && rd64(p) == XB_OFFLINE_ID && rd32(p+12) == 2);
    CHECK(CALL(528,0) == 2 && CALL(528,1) == 0);
    CHECK(!CALL(530,0,0xfc,p) && rd32(p));
    CHECK(CALL(590,0,0,0x58039,0x5803a) == ERROR_NO_MORE_FILES);
    CHECK(CALL(73,1,p) == 0x86 && rd16(p+10) == 0x0250 && rd32(p+12) == xb_ip);
    CHECK(!CALL(54,1,p+40,p+48));
    CHECK(!CALL(57,1,p,p+40,p+64) && rd32(p+64) == xb_ip);
    CHECK(!CALL(60,1,xb_ip,p+68,p+104));
    CHECK(!memcmp(guest(p),guest(p+68),36) && rd64(p+40) == rd64(p+104));
    port_log("NETTEST PASS dual XUID, MAC, privilege, XNADDR round trip\n");
}

static void offline_package(void)
{
    u32 p = base+7000, data = p+64;
    memcpy(guest(p),"NETCHECK",9);
    wr32(data,1);
    wr32(data+4,1);
    memcpy(guest(data+0x108),"offline-fixture",16);
    CHECK(!CALL(600,0,p,data,3,p+20,0,0) && rd32(p+20) == 1);
    CHECK(!CALL(610,0,data,p+24,p+32,0) && rd32(p+24) && rd64(p+32) == XB_OFFLINE_ID);
    CHECK(!CALL(602,p,0));
    port_log("NETTEST PASS opened existing offline package, creator XUID preserved\n");
}

static void sockets_test(void)
{
    u32 p = base+128, vec = p+32, ov = p+64;
    u32 rx = CALL(3,1,2,2,254), tx = CALL(3,1,2,2,17);
    CHECK(rx != UINT32_MAX && tx != UINT32_MAX);
    event = CALL(29,0);
    CHECK(event);
    wr16(p,2);
    wr32(p+4,INADDR_LOOPBACK);
    wr32(p+16,16);
    CHECK(!CALL(11,1,rx,p,16) && !CALL(9,1,rx,p,p+16));
    CHECK(!CALL(35,1,rx,event,FD_READ));
    wr32(p+20,event);
    wr32(p+24,0x12345678);
    CHECK(CALL(24,1,tx,p+24,4,0,p,16) == 4);
    CHECK(CALL(33,1,p+20,0,1500,0) == 0);
    CHECK(CALL(18,1,rx,p+28,4,0) == 4 && rd32(p+28) == 0x12345678);
    CHECK(!CALL(35,1,rx,0,0) && CALL(32,event));
    wr32(vec,2); wr32(vec+4,p+28);
    wr32(vec+8,2); wr32(vec+12,p+30);
    wr32(ov+16,event);
    wr32(p+28,0);
    CHECK(CALL(19,1,rx,vec,2,p+48,p+52,ov,0) == UINT32_MAX && CALL(27,0) == WSA_IO_PENDING);
    CHECK(!CALL(16,1,rx,ov,p+48,0,p+52) && CALL(27,0) == WSA_IO_INCOMPLETE);
    CHECK(CALL(24,1,tx,p+24,4,0,p,16) == 4);
    CHECK(!CALL(33,1,p+20,0,1500,0));
    CHECK(CALL(16,1,rx,ov,p+48,1,p+52) && rd32(p+48) == 4 && rd32(p+28) == 0x12345678);
    CHECK(!CALL(4,1,rx) && !CALL(4,1,tx));
    u32 server = CALL(3,1,2,1,6), client = CALL(3,1,2,1,6);
    wr16(p+2,0);
    CHECK(!CALL(11,1,server,p,16) && !CALL(9,1,server,p,p+16) && !CALL(13,1,server,1));
    CHECK(!CALL(12,1,client,p,16));
    u32 peer = CALL(14,1,server,0,0);
    CHECK(peer != UINT32_MAX && CALL(22,1,client,p+24,4,0) == 4);
    wr32(vec,1); wr32(vec+4,peer); wr32(vec+8,1); wr32(vec+12,0);
    CHECK(CALL(15,1,0,vec,0,0,vec+8) == 1 && CALL(34,peer,vec));
    CHECK(CALL(18,1,peer,p+28,4,0) == 4 && rd32(p+28) == 0x12345678);
    CHECK(!CALL(4,1,peer) && !CALL(4,1,client) && !CALL(4,1,server));
    port_log("NETTEST PASS VDP/UDP, WSA event, pending scatter receive, TCP/select\n");
}

static void create_session(void)
{
    u32 p = base+512, info = base+640;
    CHECK(!CALL(790,p) && !CALL(791,rd32(p),p+4));
    session = rd32(p+4);
    wr32(p,session); wr32(p+4,host ? 0x29 : 0x28); wr32(p+8,4);
    wr32(p+20,info); wr32(p+24,p+56);
    CHECK(!CALL(503,0xfb,0xb0010,0,p,28));
    wr32(p+4,1); wr32(p+8,0); wr32(p+12,p+32); wr32(p+16,0);
    CHECK(!CALL(503,0xfb,0xb0012,0,p,20));
    wr32(p+4,256); wr32(p+8,base+768);
    CHECK(!CALL(503,0xfb,0xb001d,0,p,24) && rd32(base+800) == 1);
    if (host) {
        wr32(p+16,0x800a); wr32(p+20,7);
        CHECK(!CALL(503,0xfb,0xb0006,0,p,24));
        wr32(p+48,0xfeed7890);
        CHECK(!CALL(69,1,info,p+48,4,0,5));
        port_log("NETTEST PASS host creation, membership, details and QoS listen\n");
    }
}

static int discover(void)
{
    u32 p = base+1100, out = p+64, info = base+640;
    wr32(p+8,4); wr32(p+24,4096); wr32(p+28,out);
    u32 ov = base+5400;
    wr32(ov+12,event);
    CHECK(CALL(32,event));
    CHECK(CALL(508,0xfb,0xb0016,ov,p,32,0) == ERROR_IO_PENDING);
    CHECK(!CALL(507,ov,0,1));
    if (!rd32(out)) return 0;
    CHECK(rd32(out+4) == out+8 && rd32(out+68) == 3);
    CHECK(rd32(out+88) >= 1 && rd32(rd32(out+96)) == 0x800a);
    memcpy(guest(info),guest(out+8),60);
    wr32(p,info+8); wr32(p+4,info); wr32(p+8,info+44);
    CHECK(CALL(32,event));
    CHECK(!CALL(70,1,1,p,p+4,p+8,0,0,0,1,0,0,event,p+12));
    u32 q = rd32(p+12);
    CHECK(rd32(q) == 1 && !rd32(q+4) && rd8(q+8) == 11 && rd16(q+14) == 4);
    CHECK(rd32(rd32(q+16)) == 0xfeed7890 && rd16(q+20) > 0);
    CHECK(!CALL(72,1,q));
    CHECK(xb_test_select_room());
    port_log("NETTEST PASS LAN search, remote QoS payload and overlay Join selection\n");
    return 1;
}

static void accept_invite(void)
{
    u32 p = base+5600, args = p+16, out = p+560;
    CHECK(rd32(p) == XB_INVITE && !rd32(p+4));
    wr32(args+12,p+8); wr32(args+28,out); wr32(args+512,2);
    CHECK(!CALL(502,0xfc,0x58023,p,args));
    CHECK(rd64(out) == xb_online_id && rd64(out+8) && rd64(out+8) != xb_online_id);
    CHECK(rd32(out+16) == xb_title && rd64(out+20) == rd64(base+640));
    CHECK(CALL(502,0xfc,0x58023,p,args) == ERROR_NOT_FOUND);
    create_session();
    CHECK(!CALL(522,0,1,p) && rd64(p) == XB_OFFLINE_ID);
    CHECK(CALL(30,event));
    port_log("NETTEST PASS v2 invite consumed once, distinct online peers, offline XUID preserved\n");
}

/* Exercise both transports through the room. The synthetic source address
 * disambiguates two peers sharing a single physical IPv4 address. */
static void tunnel_test(u32 frame)
{
    static int sent, udp_ok, tcp_ok;
    u32 p = base+6600, data = p+32, datagram = base+8192;
    if (!udp) {
        udp = CALL(3,1,2,2,17);
        tcp = CALL(3,1,2,1,6);
        wr16(p,2); wr16(p+2,host ? 39261 : 39262);
        CHECK(!CALL(11,1,udp,p,16) && !CALL(11,1,tcp,p,16));
        if (host) CHECK(!CALL(13,1,tcp,1));
        wr32(p+16,1);
        CHECK(!CALL(6,1,udp,FIONBIO,p+16));
        if (host) CHECK(!CALL(6,1,tcp,FIONBIO,p+16));
    }
    if (!host && joined && !sent) {
        wr16(p+2,39261); wr32(p+4,rd32(base+648));
        wr32(data,0xabcde123);
        memset(guest(datagram),0xa5,3072);
        wr32(datagram+3068,0x12345678);
        CHECK(CALL(24,1,udp,datagram,3072,0,p,16) == 3072);
        CHECK(!CALL(12,1,tcp,p,16));
        stream = tcp;
        CHECK(!CALL(6,1,stream,FIONBIO,p+16));
        CHECK(CALL(22,1,stream,data,4,0) == 4);
        sent = 1;
    }
    if (!udp_ok) {
        wr32(p+20,16);
        if (CALL(20,1,udp,datagram,3072,0,p,p+20) == 3072) {
            CHECK(rd32(datagram) == 0xa5a5a5a5 && rd32(datagram+3068) == 0x12345678);
            CHECK(rd32(p+4) == (host ? 0x7ff40002u : 0x7ff40001u));
            if (host) CHECK(CALL(24,1,udp,datagram,3072,0,p,16) == 3072);
            udp_ok = 1;
        }
    }
    if (host && !stream) {
        u32 peer = CALL(14,1,tcp,p,p+20);
        if (peer != UINT32_MAX) {
            CHECK(rd32(p+4) == 0x7ff40002u);
            stream = peer;
        }
    }
    if (stream && !tcp_ok && CALL(18,1,stream,data,4,0) == 4) {
        CHECK(rd32(data) == 0xabcde123);
        if (host) CHECK(CALL(22,1,stream,data,4,0) == 4);
        tcp_ok = 1;
    }
    if (udp_ok && tcp_ok && tcp_ok != 2) {
        port_log("NETTEST PASS v2 routed UDP and TCP payloads\n");
        tcp_ok = 2;
    }
    CHECK((tcp_ok && udp_ok) || frame < (host ? 340u : 185u));
}

void xb_net_test(u32 frame)
{
    static int selected;
    if (!base) {
        base = xb_alloc_block(12288,16);
        CHECK(base);
        memset(guest(base),0,12288);
        CHECK(getenv("XB_NET_TEST_ROLE"));
        host = !strcmp(getenv("XB_NET_TEST_ROLE"),"host");
        identity();
        offline_package();
        sockets_test();
        if (host) create_session();
        else listener = CALL(650,2,4);
    }
    tunnel_test(frame);
    if (host || joined) return;
    if (!selected && frame % 10 == 1) selected = discover();
    if (selected && CALL(651,listener,XB_INVITE,base+5600,base+5604)) {
        accept_invite();
        joined = 1;
    }
    CHECK(joined || frame < 180);
}
