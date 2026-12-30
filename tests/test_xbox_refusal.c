/* Real identity refusal, first-player idle callback, shutdown and watchdog.
 * No socket, guest dispatch, render device or wall-clock timeout. */
#include <assert.h>
#include <windows.h>
#include "xbp.h"
#include "xbp_net.h"
#include "xbp_d3d.h"
#include "host.h"
#include "rewind.h"
#include "xbp_rewind_internal.h"
#include "base.h"
#include "game_log.h"
#include "netplay_ui.h"
#include "np_internal.h"
#include "port_addon.h"
#include "play_stats.h"
#include "qa_export.h"
#include "native_game.h"

static NpSession *room;
static int scripted, registered, catching_up;
static u32 s_frames;
static DWORD s_t0;
static void (*xbp_nx_report_hook)(void), (*xbp_nm_report_hook)(void);
#define STACK_N 512u
#define RING_N 64u
static u32 xbp_stack[STACK_N], xbp_depth, xbp_ring[RING_N], xbp_ring_at;
static u32 xbp_ntouched;
u64 xbp_calls, xbp_ticks;
static u8 *xbp_touched;
const XbpFn xbp_fn_table[1] = {0};
const u32 xbp_fn_count = 1;
XbpXbe xbp_xbe;
u8 *xbp_mem;
#include "shutdown.h"

static int held, closed, finished, reported, sent, passes;
u32 now_ms(void) { return 0; }
void host_watch(NpSession *s, u32 f) { assert(s == room && held && f == 1 && !passes++); }
void service(NpSession *s) { assert(s == room && held); }
void np_disconnect(NpSession *s, int i) { (void)s; (void)i; abort(); }
static XbCpu unbound;
int qa_export_on;
static void take(void *p) { (void)p; assert(!held); held = 1; }
static void drop(void *p) { (void)p; assert(held); held = 0; }
static u32 turned(void *p) { (void)p; assert(held); return 0; }
static void drain(void *p, u32 ms) { (void)p; assert(!held && ms && sent); finished = 1; }
static void close_link(void *p) { (void)p; assert(!held && finished); closed = 1; }
static int send_packet(void *p, int peer, int reliable, const void *msg, int len)
{
    (void)p;
    const u8 *m = msg;
    assert(held && !peer && reliable && len > 1 && m[0] == M_REFUSE);
    static const char why[] = "Different executable build. Install the same version.";
    assert(len == sizeof why && !memcmp(m + 1, why, sizeof why - 1));
    ++sent;
    return 0;
}
void port_log(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
}
void port_log_flush(void) { fflush(stdout); }
void game_log_end(const char *s, int c, int save) { (void)s; (void)c; (void)save; }
void game_log_exit(int code)
{
    assert(!held && reported && !xbp_frame_number());
    if (code == 1) assert(closed && !room && sent == 1 && passes == 1);
    exit(code);
}
XbCpu *xbp_cur_cpu(void) { return &unbound; }
const char *port_log_path(void) { return "check"; }
u8 *xbp_ram(u32 address, u32 len)
{
    assert(address >= XBP_KBLK && len == 4);
    return NULL;
}
void gfx_pump_mine(void) {}
int qa_export_end(int code) { return code; }
NpSession *np_current(void) { return room; }
void np_mark_live(NpSession *s) { assert(!s); }
void np_release(NpSession *s) { (void)s; }
void np_channels_free(NpSession *s) { (void)s; }
void np_live_register(const NpGame *g, const NpConfig *c) { (void)g; (void)c; }
void session_netplay_inputs(int on) { assert(!on); }
void rewind_online_room(int on) { assert(!on); }
void xbp_state_end(void) {}
void xbp_rewind_shutdown(void) {}
void port_addons_shutdown(void) {}
void xbp_thread_report(void) { reported = 1; }

void xbp_kernel_report(void) {}
void xbp_hle_report(void) {}
void xbp_d3d_report(void) {}
void xbp_dsound_report(void) {}
void xbp_libc_report(void) {}
void xbp_kmem_report(void) {}
void xbp_ksync_report(void) {}
void xbp_kio_report(void) {}
void xbp_mem_report(void) {}
void play_stats_report(void) {}
void pg_native_split_report(void) {}

int main(int argc, char **argv)
{
    assert(argc == 2);
    if (!strcmp(argv[1], "partial")) {
        unbound.fs_base = XBP_KBLK;
        xbp_mem = (u8 *)&unbound;
        return (int)watchdog(NULL);
    }
    if (!strcmp(argv[1], "watchdog")) return (int)watchdog(NULL);
    room = calloc(1, sizeof *room);
    assert(room);
    room->host = 1;
    room->g.log = log_line;
    room->t = (NpTransport){.lock = take, .unlock = drop, .send = send_packet, .turned_away = turned,
                            .finish = drain, .stop = close_link};
    room->identity[0] = M_IDENT;
    u8 peer[sizeof room->identity];
    memcpy(peer, room->identity, sizeof peer);
    scripted = 2;
    wait_pump(NULL, NP_WAIT_FIRST, 0); /* nobody has attempted to join yet */
    take(NULL);
    assert(np_identical(room, 0, peer, sizeof peer));
    peer[9] ^= 1; /* change only the executable build */
    assert(!np_identical(room, 0, peer, sizeof peer));
    drop(NULL);
    scripted = 0;
    wait_pump(NULL, NP_WAIT_FIRST, 1); /* live lobbies can still admit someone else */
    scripted = 2;
    wait_pump(NULL, NP_WAIT_PLAYER, 1); /* ongoing games are unaffected */
    room->g.idle = wait_pump;
    take(NULL);
    wait_for(room, 1, NP_WAIT_FIRST, 0);
    return 99; /* a hung host would go around the wait loop again */
}
