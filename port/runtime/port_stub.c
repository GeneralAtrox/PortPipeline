/* Stubs and missing dispatch rows. A call of a function the port has no code for ends the run (exit code 3): it cannot
 * go on correctly with a made-up 0. Two things let it go on: the target is in game.json "allow_stubs", or the run is
 * for bring-up (--allow-stubs, or --survey 1). Then the first call of each stub is logged in order, every call is
 * counted and it returns 0. --must-work's list ends the run in every case.
 * port_dead_hw is the third kind: library code for a device no port has, which answers "no device" in every run. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "port.h"
#include "port_config.h"
#include "port_stub.h"
#include "survey.h"

#define SLOTS 8192u /* power of two; the table fills to at most SLOTS - 1 distinct stubs */

typedef struct {
    u32 addr;
    const char *name;
    u32 calls;
    u32 order;
} Hit;

static Hit g_hits[SLOTS];
static u32 g_distinct;
static u32 g_total;
static u32 g_last;

#ifndef PORT_ALLOW_STUBS /* game.json allow_stubs: "name-or-address", each with its comma */
#define PORT_ALLOW_STUBS
#endif
static const char *const kAllowed[] = {PORT_ALLOW_STUBS NULL};
static int g_allow_all; /* --allow-stubs */

#define MISSING_MAX 256u
static Hit g_missing[MISSING_MAX]; /* the missing dispatch targets a bring-up run went past */
static u32 g_nmissing, g_missing_calls;

#define DEAD_MAX 512u
static Hit g_dead[DEAD_MAX]; /* the dead-hardware routines called; name is the subsystem */
static u32 g_ndead, g_dead_calls;

#define MUST_MAX 64
static char g_must[MUST_MAX][64];
static int g_must_n;

int port_stub_must_work(const char *path)
{
    FILE *f = NULL;
    char line[256];
    if (fopen_s(&f, path, "r") != 0 || !f) return 0;
    while (g_must_n < MUST_MAX && fgets(line, sizeof line, f)) {
        size_t n = strcspn(line, "# \t\r\n");
        if (n == 0 || n >= sizeof g_must[0]) continue;
        memcpy(g_must[g_must_n], line, n);
        g_must[g_must_n++][n] = '\0';
    }
    fclose(f);
    port_log("must-work list: %d function(s) from %s\n", g_must_n, path);
    return 1;
}

static void check_must_work(u32 addr, const char *name)
{
    char why[160];
    for (int i = 0; i < g_must_n; i++)
        if (!strcmp(g_must[i], name)) {
            snprintf(why, sizeof why, "first must-work stub reached: %08x %s", addr, name);
            port_exit(why, 3);
        }
}

void port_stubs_allow(void) { g_allow_all = 1; }

static int allowed(u32 addr, const char *name)
{
    char hex[9];
    if (g_allow_all || g_survey) return 1;
    snprintf(hex, sizeof hex, "%08x", addr);
    for (int i = 0; kAllowed[i]; i++)
        if (!strcmp(kAllowed[i], hex) || !strcmp(kAllowed[i], name)) return 1;
    return 0;
}

static void stop(const char *what, u32 addr, const char *name)
{
    char why[200];
    snprintf(why, sizeof why, "%s: %08x%s%s", what, addr, *name ? " " : "", name);
    port_log("%s\n  at vblank %u; called through (port.map names these; tools/symbolize.py):\n", why, port_vblank_count());
    dispatch_log_callers();
    port_exit(why, 3);
}

static void first_call(u32 addr, const char *name)
{
    check_must_work(addr, name);
    if (!allowed(addr, name)) stop("FATAL STUB", addr, name);
}

void port_missing_dispatch(u32 target)
{
    u32 a = guest_fold(target), i = 0;
    if (!target) return; /* a null pointer keeps each caller's own handling */
    g_missing_calls++;
    while (i < g_nmissing && g_missing[i].addr != a) i++;
    if (i < g_nmissing) {
        g_missing[i].calls++;
        return;
    }
    if (!allowed(a, "")) stop("FATAL MISSING DISPATCH", a, "");
    if (g_nmissing >= MISSING_MAX) return; /* counted in the total only */
    g_missing[i].addr = a;
    g_missing[i].calls = 1;
    g_missing[i].order = ++g_nmissing;
}

u32 port_stub(u32 addr, const char *name)
{
    u32 i = (addr * 2654435761u) & (SLOTS - 1);
    while (g_hits[i].addr && g_hits[i].addr != addr) i = (i + 1) & (SLOTS - 1);
    Hit *h = &g_hits[i];
    g_total++;
    g_last = addr;
    if (!h->addr) {
        if (g_distinct >= SLOTS - 1u) { /* full but for the empty slot that ends every probe: counted only */
            first_call(addr, name);
            return 0;
        }
        h->addr = addr;
        h->name = name;
        h->order = ++g_distinct;
        port_log("STUB #%u %08x %s\n", h->order, addr, name);
        h->calls++;
        first_call(addr, name);
        return g_survey ? survey_stub(addr, name, 1) : 0;
    }
    h->calls++;
    return g_survey ? survey_stub(addr, name, 0) : 0;
}

u32 port_dead_hw(u32 pc, const char *subsystem)
{
    u32 i = 0;
    g_dead_calls++;
    while (i < g_ndead && g_dead[i].addr != pc) i++;
    if (i >= DEAD_MAX) return 0; /* counted in the total only */
    if (i == g_ndead) {
        g_dead[i].addr = pc;
        g_dead[i].name = subsystem;
        g_dead[i].order = ++g_ndead;
        port_log("DEAD HW #%u %08x %s: no such device, the call answers so (at vblank %u)\n", g_ndead, pc, subsystem,
                 port_vblank_count());
    }
    g_dead[i].calls++;
    return 0;
}

static int by_calls(const void *a, const void *b)
{
    const Hit *x = (const Hit *)a, *y = (const Hit *)b;
    return x->calls < y->calls ? 1 : x->calls > y->calls ? -1 : 0;
}

void port_stub_hot(int top)
{
    Hit *all = (Hit *)malloc(sizeof(Hit) * (g_distinct ? g_distinct : 1));
    u32 n = 0;
    if (!all) return;
    for (u32 i = 0; i < SLOTS; i++)
        if (g_hits[i].addr) all[n++] = g_hits[i];
    qsort(all, n, sizeof(Hit), by_calls);
    for (u32 i = 0; i < n && (int)i < top; i++)
        port_log("  %10u calls  %08x %s (first #%u)\n", all[i].calls, all[i].addr, all[i].name, all[i].order);
    free(all);
}

void port_stub_report(void)
{
    port_log("STUBS: %u distinct stubbed functions called, %u calls; last stub called: %08x\n", g_distinct, g_total,
             g_last);
    port_stub_hot(15);
    if (g_nmissing) port_log("MISSING DISPATCH: %u distinct targets, %u calls went past (each returned 0)\n", g_nmissing, g_missing_calls);
    for (u32 i = 0; i < g_nmissing; i++)
        port_log("  %10u calls  %08x has no dispatch row (first #%u)\n", g_missing[i].calls, g_missing[i].addr, g_missing[i].order);
    if (g_ndead) port_log("DEAD HW: %u distinct routines, %u calls answered \"no device\"\n", g_ndead, g_dead_calls);
    for (u32 i = 0; i < g_ndead; i++)
        port_log("  %10u calls  %08x %s (first #%u)\n", g_dead[i].calls, g_dead[i].addr, g_dead[i].name, g_dead[i].order);
    for (u32 i = 0; g_survey && i < SLOTS; i++) /* the survey's counts: every stub */
        if (g_hits[i].addr)
            port_log("SURVEY count stub %08x %u first #%u\n", g_hits[i].addr, g_hits[i].calls, g_hits[i].order);
    survey_report();
}
