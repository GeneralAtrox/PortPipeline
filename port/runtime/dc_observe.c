/* Guest call diagnostics and compatibility with port_hook_call. The typed
 * dc_hook_add sites run in the callee so translated and direct calls agree. */
#include "platform.h"
#include "dc_devices.h"
#include "port.h"
#include "port_dispatch.h"
#include "dc_observe.h"
#include "dc_native_c.h"

/* The guest address of a host function readable C handed over as a pointer (a callback it stored where the original
 * stores a guest address): the dispatch table's row for it, 0 if none. The last few are kept. */
#define TX_HOST_CACHE 64u
static struct {
    u32 host, guest;
} g_host_cache[TX_HOST_CACHE];

u32 dc_guest_of_host(u32 host)
{
    u32 slot = (host >> 4) % TX_HOST_CACHE;
    if (g_host_cache[slot].host == host) return g_host_cache[slot].guest;
    for (int c = 0; c < port_dispatch_nchunks; c++)
        for (int i = 0; i < *port_dispatch_chunks[c].n; i++)
            if ((u32)(uintptr_t)port_dispatch_chunks[c].rows[i].fn == host) {
                g_host_cache[slot].host = host;
                g_host_cache[slot].guest = port_dispatch_chunks[c].rows[i].addr;
                return g_host_cache[slot].guest;
            }
    return 0;
}

/* A target with no host function, or one called by argument words, is logged the first time it is called, whatever
 * came before: the first 64 calls used to hide a late one behind a loop (per-character code a game loads late). */
#define NO_FN_SEEN 1024u
#define FIRST_SLOTS 4096u /* a power of two over NO_FN_SEEN: the table is never full */
int dc_first_call(int words, u32 target)
{
    static u32 seen[2][FIRST_SLOTS]; /* open addressing; a slot is taken where used[] says so */
    static unsigned char used[2][FIRST_SLOTS];
    static u32 n[2];
    static int full_logged[2];
    u32 slot = ((target >> 2) ^ (target >> 14)) % FIRST_SLOTS;
    while (used[words][slot]) {
        if (seen[words][slot] == target) return 0;
        slot = (slot + 1u) % FIRST_SLOTS;
    }
    if (n[words] == NO_FN_SEEN) {
        if (!full_logged[words]++)
            port_log("tx: more than %u distinct targets %s; later ones are not logged\n", NO_FN_SEEN,
                     words ? "called by argument words" : "with no host function");
        return 0;
    }
    seen[words][slot] = target;
    used[words][slot] = 1;
    n[words]++;
    return 1;
}

typedef struct Observer {
    u32 addr;
    PortCallHookFn before, after;
    void *arg;
    unsigned next;
} Observer;

static Observer observers[257];
static unsigned heads[256];
#include "dc_rewind_region.h"
static DcObserveFrame *current;
#pragma data_seg()
#pragma bss_seg()
unsigned dc_observers;

static unsigned bucket(u32 addr) { return ((addr >> 1) ^ (addr >> 13)) & 255u; }

void port_hook_skip_call(void) { if (current) current->skip = 1; }
const PortTcArgs *port_hook_args(void) { return current ? current->args : NULL; }

void port_hook_call(u32 addr, PortCallHookFn before, PortCallHookFn after, void *arg)
{
    if (dc_observers + 1 >= sizeof observers / sizeof observers[0]) {
        port_log("tx: call hook for %08x refused: %u hooks already\n", addr, dc_observers);
        return;
    }
    if (addr && !guest_is_ram(addr) && dc_guest_of_host(addr)) addr = dc_guest_of_host(addr);
    addr = guest_fold(addr);
    if ((!addr && port_native_c.n) || dc_native_c_contains(addr)) port_exit("native_c: observer collides with compiled function", 2);
    unsigned *link = &heads[bucket(addr)];
    while (*link) link = &observers[*link].next;
    Observer row = {addr, before, after, arg, 0};
    observers[++dc_observers] = row;
    *link = dc_observers;
    port_log("tx: observer_count %u, registered %08x\n", dc_observers, addr);
}

static void notify(u32 addr, int after)
{
    /* Merge wildcard and matching buckets in registration order. */
    unsigned key = bucket(addr), i = heads[key], j = key ? heads[0] : 0;
    unsigned step = 0;
    while (i || j) {
        unsigned *next = !j || (i && i < j) ? &i : &j;
        /* Preserve interleaving with devices activated between two observers. */
        step = dc_devices_step(step, after, *next);
        const Observer *row = &observers[*next];
        PortCallHookFn fn = after ? row->after : row->before;
        if (fn && (!row->addr || row->addr == addr)) fn(addr, row->arg);
        *next = row->next;
    }
    dc_devices_step(step, after, UINT32_MAX);
}

void dc_observe_enter(DcObserveFrame *frame, u32 addr, const PortTcArgs *args)
{
    frame->parent = current;
    frame->addr = addr;
    frame->args = args;
    frame->skip = 0;
    current = frame;
    notify(addr, 0);
}

void dc_observe_leave(DcObserveFrame *frame)
{
    notify(frame->addr, 1);
    current = frame->parent;
}
