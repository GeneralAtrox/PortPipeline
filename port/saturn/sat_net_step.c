/* A VBlank can interrupt a translated call or an entire native menu.
 * Keep the last resumable SH-2 call plus the tiny pad journal from there
 * to the current blank. No C stacks, fibers or pointers go on the wire.
 * The network fiber stays on the game thread while the master unwinds
 * through its normal state-load path and yields at the next blank. */
#include <windows.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#define SAT_NET_INTERNAL
#include "sat_net.h"
#include "sat_sys.h"
#include "sat_game.h"
#include "sat_native.h"
#include "sat_cpu.h"
u32 *sat_mem_reads_at(void);
#include "sat_scsp.h"
#include "sat_screen.h"
#include "save_state.h"
#include "netplay_ui.h"
#include "sat_stack_clean.h"

#define S sat_net
typedef struct Pads { u8 mask, keys[SAT_MAX_SEATS * 2]; } Pads;
typedef struct Anchor {
    unsigned refs;
    u8 *encoded;
    SaveStateIn *local;
    u32 size, count, capacity;
    Pads *pads;
} Anchor;
/* Interpreter re-entry can leave different scratch words on an open
 * SH-2 stack. Preserve both memory banks at the exact tick boundary.
 * The wire codec compresses them together with the earlier checkpoint. */
enum { BANKS = 2 * SAT_WRAM_SIZE };
typedef struct Token { Anchor *from; u32 count, reads; u8 ram[BANKS]; } Token;
static void take_ram(u8 *ram)
{
    memcpy(ram, sat_ram_h(), SAT_WRAM_SIZE);
    memcpy(ram + SAT_WRAM_SIZE, sat_ram_l(), SAT_WRAM_SIZE);
}
static void put_ram(const u8 *ram, u32 reads)
{
    memcpy(sat_ram_h(), ram, SAT_WRAM_SIZE);
    memcpy(sat_ram_l(), ram + SAT_WRAM_SIZE, SAT_WRAM_SIZE);
    *sat_mem_reads_at() = reads;
    sat_native_reset(); /* the journal ran since sat_state_load, now RAM changes again */
}
static Anchor *current;
static Pads last;
static void *network, *master;
static int replay, loading, applied;
static const SaveStateIn *restore;
extern jmp_buf sat_state_jb;

int sat_net_silent(void) { return replay; }
int sat_net_remote(void) { return loading || (S.on && !S.host); }

static void drop(Anchor *a)
{
    if (!a || --a->refs) return;
    save_state_free(a->local);
    free(a->encoded);
    free(a->pads);
    free(a);
}

void sat_net_reset(void)
{
    drop(current);
    current = NULL;
    sat_native_reset();
    last = (Pads){0};
    sat_net_accept_tick(NULL, 0, &(NpTick){0});
}

static void apply(Pads p)
{
    NpTick t = {0};
    last = p;
    t.present = p.mask;
    memcpy(t.input, p.keys, sizeof p.keys);
    sat_net_accept_tick(NULL, 0, &t);
    sat_online_frame(sat_vblank_count() + 1, (p.mask & 2) != 0);
}

static void append(Anchor *a, Pads p)
{
    if (a->count == a->capacity) {
        u32 cap = a->capacity ? 2 * a->capacity : 64;
        Pads *v = realloc(a->pads, cap * sizeof *v);
        if (!v) { port_exit("netplay: pad journal allocation", PORT_EXIT_NET_FAILED); return; }
        a->pads = v, a->capacity = cap;
    }
    a->pads[a->count++] = p;
}

void sat_net_record(const NpTick *tick)
{
    Pads p;
    p.mask = (u8)tick->present;
    memcpy(p.keys, tick->input, sizeof p.keys);
    append(current, p);
    apply(p);
}

/* Called only by the state provider, after sat_call_unsafe has passed.
 * Hosts amortise the checked encoder. Clients need a cheap private token. */
void sat_net_checkpoint(void)
{
    Anchor *a = calloc(1, sizeof *a);
    size_t bytes = 0;
    if (!a) return;
    a->refs = 1;
    if (S.host) save_state_encode(0, &a->encoded, &a->size);
    else a->local = save_state_snapshot(&bytes), a->size = (u32)bytes;
    if (!a->local && !a->encoded) { drop(a); return; }
    append(a, last);
    drop(current);
    current = a;
}

static void *capture(void *ctx, u32 tick, size_t *bytes)
{
    (void)ctx;
    /* A host checkpoint can carry more than twelve blanks of input.
     * Limit new predictions, but always rebuild the already simulated
     * ticks after a correction. The v2 replay needs a token for each. */
    if (tick >= S.tick && ((S.stop && sat_vblank_count() + 1 == S.stop) || current->count > 12)) return NULL;
    Token *t = malloc(sizeof *t);
    if (t) {
        t->from = current, t->count = current->count;
        t->reads = *sat_mem_reads_at();
        take_ram(t->ram);
        current->refs++;
        *bytes = current->size + sizeof *t;
    }
    return t;
}

static void release(void *ctx, void *token)
{
    Token *t = token;
    (void)ctx;
    drop(t->from);
    free(t);
}

/* A checkpoint is inside a frame, with pad 0 of the journal already
 * latched. Reaching the following VBlank consumes no further input. */
static int resume(Anchor *a, u32 count)
{
    replay = 1;
    restore = a->local;
    apply(a->pads[0]);
    SwitchToFiber(master);
    if (applied) {
        for (u32 i = 1; i < count; i++) {
            apply(a->pads[i]);
            SwitchToFiber(master);
        }
        sat_scsp_sync();
        a->refs++;
        drop(current);
        current = a;
        a->count = count;
    }
    replay = 0;
    return applied;
}

static int rollback(void *ctx, void *token)
{
    Token *t = token;
    (void)ctx;
    if (!resume(t->from, t->count)) return 0;
    put_ram(t->ram, t->reads);
    return 1;
}

static void step(void *ctx, const NpTick *tick)
{
    (void)ctx;
    replay = 1;
    sat_net_record(tick);
    SwitchToFiber(master);
    sat_scsp_sync();
    replay = 0;
}

static int pack(void *ctx, u8 **data, u32 *size)
{
    Anchor *a = current;
    (void)ctx;
    if (!a || !a->encoded || a->count > 1000000) return 0;
    *size = 8 + BANKS + a->size + a->count * sizeof(Pads);
    *data = malloc(*size);
    if (!*data) return 0;
    sat_net_put32(*data, a->size);
    sat_net_put32(*data + 4, *sat_mem_reads_at());
    take_ram(*data + 8);
    memcpy(*data + 8 + BANKS, a->encoded, a->size);
    memcpy(*data + 8 + BANKS + a->size, a->pads, a->count * sizeof(Pads));
    return 1;
}

static int unpack(void *ctx, const u8 *data, u32 size)
{
    (void)ctx;
    if (size < 8 + BANKS + sizeof(Pads)) return 0;
    u32 n = sat_net_get32(data);
    if (n > size - 8 - BANKS - sizeof(Pads) || (size - 8 - BANKS - n) % sizeof(Pads)) return 0;
    u32 count = (size - 8 - BANKS - n) / sizeof(Pads);
    if (count > 1000000) return 0;
    Anchor *a = calloc(1, sizeof *a);
    if (!a) return 0;
    a->refs = 1, a->size = n;
    a->local = save_state_decode(data + 8 + BANKS, n, NULL);
    a->pads = malloc(count * sizeof(Pads));
    if (!a->local || !a->pads) { drop(a); return 0; }
    memcpy(a->pads, data + 8 + BANKS + n, count * sizeof(Pads));
    a->capacity = count;
    int det = sat_sys_det(), fast = sat_sys_fast();
    if (!S.on) sat_sys_set_det(1);
    loading = 1;
    int ok = resume(a, count);
    loading = 0;
    if (ok) put_ram(data + 8, sat_net_get32(data + 4));
    else if (!S.on) sat_sys_set(sat_sys_hz(), fast), sat_sys_set_det(det);
    if (ok) port_log("netplay: restored host checkpoint %u + %u blanks\n", save_state_vblank(a->local), count-1);
    drop(a);
    return ok;
}

void sat_net_rollback(NpRollbackOps *ops)
{
    *ops = (NpRollbackOps){capture, rollback, release, step, NULL, pack, unpack};
}

static VOID WINAPI driver(void *arg)
{
    (void)arg;
    sat_stack_clean(1);
    for (;;) {
        if (sat_net_poll()) {
            if (current) sat_net_frame();
            if (S.on && (!current || current->count >= (S.host ? 26u : 5u))) sat_net_request();
        }
        SwitchToFiber(master);
    }
}

void sat_net_vblank(void)
{
    if (!S.on && !np_live_available()) return;
    if (!network) {
        master = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiber(NULL);
        network = CreateFiber(0, driver, NULL);
        if (!network || !master) { port_exit("netplay: cannot create game fiber", PORT_EXIT_NET_FAILED); return; }
    }
    /* The task that reached VBlank can change on every switch. */
    master = GetCurrentFiber();
    for (;;) {
        SwitchToFiber(network);
        if (!restore) break;
        applied = sat_net_apply(restore);
        restore = NULL;
        if (applied) {
            sat_screen_close();
            if (sat_task_on) sat_task_unwind();
            longjmp(sat_state_jb, 1);
        }
    }
    /* Translated calls and resumed interpreter frames can read different
     * numbers of stack words. Start the polling quanta at the same phase
     * on every peer before the interrupt, including during replay. */
    if (sat_net_on()) {
        g_cpu[MASTER].calls &= ~0xfffu;
        g_cpu[SLAVE].calls &= ~0xfffu;
    }
}
