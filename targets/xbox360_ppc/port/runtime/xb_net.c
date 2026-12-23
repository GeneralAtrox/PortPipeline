#include "xb_net_internal.h"
#include "xb_game.h"

u32 xb_ip, xb_title;
u64 xb_online_id;
static u32 empty_enums[32];
static volatile LONG enabled;
static SRWLOCK peer_lock = SRWLOCK_INIT;
static struct { u32 ip; u8 addr[36], kid[8]; } peers[32];
static unsigned next_peer;

static u32 title_id(void)
{
#ifdef XB_TITLE_ID
    return XB_TITLE_ID;
#else
    static const struct { const char *name; u32 title; } games[] = {
        {"Full Auto", 0x534507d5}, {"Kameo", 0x4d5307d2}, {"Soulcalibur IV", 0x4e4d07e0},
        {"Kameo - Elements of Power", 0x4d5307d2}, {"Viva Pi\xc3\xb1" "ata", 0x4d5307f2},
        {"Too Human", 0x4d5307de}, {"Viva Pinata", 0x4d5307f2},
        {"Puzzle Quest 2", 0x58410a3c}, {"Renegade Ops", 0x58410abe}
    };
    for (unsigned i = 0; i < XB_COUNT(games); ++i)
        if (!_stricmp(XB_GAME_NAME, games[i].name)) return games[i].title;
    return 0;
#endif
}

int xb_net_enabled(void) { return enabled != 0; }
int xb_profile_id(u64 id) { return id == XB_OFFLINE_ID || (enabled && id == xb_online_id); }

u64 xb_hash(const char *text)
{
    u64 h = 14695981039346656037ull;
    while (*text) h = (h ^ (u8)*text++) * 1099511628211ull;
    return h;
}

static u64 profile(void)
{
    char root[MAX_PATH], full[MAX_PATH], path[MAX_PATH+16];
    xb_save_dir(root,sizeof root);
    DWORD len = port_full_path_name(root,sizeof full,full,NULL);
    u64 id = 0x0009000000000000ull | (xb_hash(len && len < sizeof full ? full : root) & 0xffffffffffffull);
    snprintf(path,sizeof path,"%s\\_xuid.bin",root);
    HANDLE file = port_create_file(path,GENERIC_READ|GENERIC_WRITE,0,NULL,OPEN_ALWAYS,0,NULL);
    if (file != INVALID_HANDLE_VALUE) {
        u64 saved;
        DWORD n;
        if (ReadFile(file,&saved,sizeof saved,&n,NULL) && n == sizeof saved && (saved >> 48) == 9)
            id = saved;
        else {
            SetFilePointer(file,0,NULL,FILE_BEGIN);
            if (!WriteFile(file,&id,sizeof id,&n,NULL) || n != sizeof id)
                port_log("XNet: could not persist profile\n");
        }
        CloseHandle(file);
    }
    return id;
}

static void enable(void)
{
    WSADATA data;
    char addr[32];
    IN_ADDR ip;
    if (enabled || WSAStartup(MAKEWORD(2,2), &data)) return;
    xb_ip = np_preferred_address(addr, sizeof addr) && inet_pton(AF_INET, addr, &ip) == 1
        ? ntohl(ip.s_addr) : INADDR_LOOPBACK;
    xb_online_id = profile();
    np_lobby_set_url(NP_LOBBY_DEFAULT_URL);
    if (xb_rooms_init()) xb_online_id ^= GetCurrentProcessId();
    InterlockedExchange(&enabled, 1);
    port_log("XNet: title %08x IPv4 %08x, online profile %016llx\n", xb_title, xb_ip, xb_online_id);
}

void xb_net_init(void)
{
    const char *opt = getenv("XB_NETPLAY");
    xb_title = title_id();
    if (xb_title && (!opt || strcmp(opt,"0"))) enable();
}

void xb_net_tick(void)
{
    if (enabled) xb_rooms_tick();
}

void xb_net_shutdown(void)
{
    if (!InterlockedExchange(&enabled,0)) return;
    xb_rooms_shutdown();
    xb_probe_stop();
    WSACleanup();
}

void xb_address(u32 p, u32 ip)
{
    memset(guest(p), 0, 36);
    wr32(p, ip);
    wr32(p+4, ip);
    wr16(p+8, 3074);
    wr16(p+10, 0x0250);
    wr32(p+12, ip);
    wr64(p+16, ip == xb_ip ? xb_online_id : ip);
}

int xb_key(u32 kid, u32 key, int live)
{
    if (!valid(kid, 8) || !valid(key, 16)) return WSAEFAULT;
    if ((!xb_check_random(guest(kid), 8) && BCryptGenRandom(NULL, guest(kid), 8, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) ||
        (!xb_check_random(guest(key), 16) && BCryptGenRandom(NULL, guest(key), 16, BCRYPT_USE_SYSTEM_PREFERRED_RNG))) return WSASYSCALLFAILURE;
    wr8(kid, (u8)((rd8(kid) & 15) | (live ? 0x90 : 0)));
    return 0;
}

static u32 translate(unsigned ord, u32 x, u32 y, u32 z)
{
    if (ord == 57 && (!valid(x,36) || !valid(z,4))) return WSAEFAULT;
    if (ord == 60 && (!valid(y,36) || (z && !valid(z,8)))) return WSAEFAULT;
    u32 ip = ord == 57 ? (rd32(x) ? rd32(x) : rd32(x+4)) : x;
    if (!ip) return WSAEINVAL;
    if (ord == 57 && ip-XB_DIR_IP < 32) {
        if (!xb_connect_async(ip,valid(y,8) ? guest(y) : NULL)) return WSAEHOSTUNREACH;
        ip = XB_HOST_IP;
    } else if (ord == 57) ip = xb_tunnel_ip(ip);
    if (ord == 63 && ip == XB_HOST_IP) xb_disconnect(0);
    AcquireSRWLockExclusive(&peer_lock);
    unsigned i = 0;
    while (i < XB_COUNT(peers) && peers[i].ip != ip) ++i;
    if (ord == 57) {
        if (i == XB_COUNT(peers)) i = next_peer++ % XB_COUNT(peers);
        peers[i].ip = ip;
        memcpy(peers[i].addr, guest(x), 36);
        if (valid(y,8)) memcpy(peers[i].kid, guest(y), 8);
        else memset(peers[i].kid, 0, 8);
        wr32(z, ip);
    } else if (ord == 63) {
        if (i < XB_COUNT(peers)) peers[i].ip = 0;
    } else if (i < XB_COUNT(peers)) {
        memcpy(guest(y), peers[i].addr, 36);
        if (z) memcpy(guest(z), peers[i].kid, 8);
    } else {
        xb_address(y, ip);
        if (z) wr64(z, 0);
    }
    ReleaseSRWLockExclusive(&peer_lock);
    return 0;
}

static int enum_index(u32 token)
{
    for (int i = 0; i < 32; ++i) if (empty_enums[i] == token) return i;
    return -1;
}

void xb_enum_closed(u32 token) /* xb_room_lock held */
{
    int i = enum_index(token);
    if (i >= 0) empty_enums[i] = 0;
}

static u32 stats_enum(u32 bytes, u32 out)
{
    if (!valid(bytes,4) || !valid(out,4)) return ERROR_INVALID_PARAMETER;
    AcquireSRWLockExclusive(&xb_room_lock);
    int i = enum_index(0);
    HANDLE h = i < 0 ? NULL : CreateEventA(NULL,TRUE,FALSE,NULL);
    if (h) {
        empty_enums[i] = xb_net_token(h);
        wr32(bytes,64);
        wr32(out,empty_enums[i]);
    }
    ReleaseSRWLockExclusive(&xb_room_lock);
    return h ? 0 : ERROR_NOT_ENOUGH_MEMORY;
}

int xb_net_import(unsigned ord, const TcArgs *a, u64 *result)
{
    if (!enabled) return 0;
    if (ord >= 1 && ord <= 36) {
#ifdef XB_COMMAND_LISTENER
        /* Keep the offline developer command listener private. */
        if ((ord == 3 && xb_caller(2) == XB_COMMAND_LISTENER) || arg(a,1) == 0x7f001f40 ||
            (ord == 34 && arg(a,0) == 0x7f001f40) ||
            (ord == 15 && valid(arg(a,2),8) && rd32(arg(a,2)+4) == 0x7f001f40)) return 0;
#endif
        return xb_sockets(ord, a, result);
    }
    u32 user = arg(a,0), x = arg(a,1), y = arg(a,2), z = arg(a,3);
    u32 rc = 0;
    switch (ord) {
    case 51: case 52:
        port_log("XNet: %s\n", ord == 51 ? "startup" : "cleanup");
        break;
    case 54: rc = xb_key(x, y, 0); break;
    case 55: case 56: case 65: break; /* direct IPv4, no key exchange */
    case 57: case 60: case 63: rc = translate(ord,x,y,z); break;
    case 58: if (z) wr32(z,x); else rc = WSAEFAULT; break;
    case 59: if (arg(a,4)) wr32(arg(a,4),x); else rc = WSAEFAULT; break;
    case 61: if (y) wr32(y,x); if (z) wr32(z,0); break;
    case 62: {
        IN_ADDR ip;
        ip.s_addr = htonl(x);
        if (!valid(y,z) || !inet_ntop(AF_INET,&ip,(char *)guest(y),z)) rc = WSAEFAULT;
        break;
    }
    case 64:
        if (valid(x,36) && y) wr64(y,rd64(x+8) & 0xffffffffffffull);
        else rc = WSAEFAULT;
        break;
    case 66: rc = 2; break;
    case 67: rc = WSAHOST_NOT_FOUND; break;
    case 68: break;
    case 69: case 70: case 71: case 72: rc = xb_probe(ord,a); break;
    case 73: case 74:
        if (!valid(x,36)) return 0;
        xb_address(x,xb_ip);
        rc = 0x84;
        break;
    case 75: rc = 11; break;
    case 309: if (user) wr64(user,0x025000000000ull | xb_ip); break;
    case 310: rc = xb_title; break;
    case 431:
        if (!user || !z) rc = ERROR_INVALID_PARAMETER;
        else xb_net_task(user,x,z);
        break;
    case 432: case 434: case 435: break;
    case 433: rc = !xb_net_close(user); break;
    case 490: {
        u32 block = xb_alloc_block(x,16);
        wr32(y,block);
        rc = block ? 0 : 0x8007000eu;
        break;
    }
    case 492: rc = !user || xb_free_block(user) ? 0 : 0x80070057u; break;
    case 501: /* XMsgCompleteIORequest */
        if (!valid(user,28)) { rc = ERROR_INVALID_PARAMETER; break; }
        wr32(user+4,z);
        wr32(user+24,y);
        wr32(user,x);
        if (rd32(user+12)) xb_token_set_event(rd32(user+12));
        break;
    case 505: case 506: rc = ERROR_NOT_SUPPORTED; break; /* no deferred XMsg queue */
    case 507: /* XamGetOverlappedResult */
        if (!valid(user,28)) { rc = ERROR_INVALID_PARAMETER; break; }
        rc = rd32(user);
        if (rc == ERROR_IO_PENDING && y && rd32(user+12)) {
            HANDLE h = xb_net_event(rd32(user+12));
            if (h && WaitForSingleObject(h,INFINITE) == WAIT_OBJECT_0) rc = rd32(user);
        }
        if (rc == ERROR_IO_PENDING) rc = ERROR_IO_INCOMPLETE;
        else if (x) wr32(x,rd32(user+4));
        break;
    case 522: case 551:
        if (user || !y) return 0;
        if (ord == 551) {
            memset(guest(y),0,40);
            wr32(y+12,2);
            memcpy(guest(y+24),"Player",7);
        }
        wr64(y,(x & 2) || (ord == 551 && !x) ? xb_online_id : XB_OFFLINE_ID);
        break;
    case 528: rc = user ? 0 : 2; break;
    case 530:
        if (!valid(y,4)) rc = ERROR_INVALID_PARAMETER;
        else {
            if (user && user != 255) rc = ERROR_NO_SUCH_USER;
            wr32(y,!rc);
        }
        break;
    case 538:
        port_log("XNet: profile settings acknowledged for user %u\n",user);
        rc = xb_overlapped_finish(z,0,0);
        break;
    case 759: rc = stats_enum(arg(a,6),arg(a,7)); break;
    case 592: {
        AcquireSRWLockShared(&xb_room_lock);
        int empty = user && enum_index(user) >= 0;
        ReleaseSRWLockShared(&xb_room_lock);
        if (!empty) return 0;
        if (valid(arg(a,4),4)) wr32(arg(a,4),0);
        rc = xb_overlapped_finish(arg(a,5),ERROR_NO_MORE_FILES,0);
        break;
    }
    case 531:
        if (z) wr32(z,0);
        rc = xb_overlapped_finish(arg(a,4),0,0);
        break;
    case 590:
        if (y != 0x58039 && user != 0xfc && x != 0xfc) return 0;
        rc = ERROR_NO_MORE_FILES;
        break;
    case 700: case 703: case 712: case 717: xb_net_ui_open(); break;
    default: return xb_session(ord,a,result);
    }
    *result = XB_STATUS(rc);
    return 1;
}
