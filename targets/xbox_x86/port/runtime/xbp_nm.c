/* Native maths routines (xbp_nm.h): the measured or forced path choice, the check build's difference count, the
 * control words seen on entry, and the report at exit (port log, and XBP_NM_REPORT=<file> for a table). Built when
 * gen_xbox_x86.py --native-math is on or check and a stretch was recognised, or game.json lists a function. */
#include <stdio.h>
#include <stdlib.h>
#include "xbp.h"
#include "base.h"
#include "xbp_nm.h"

extern void (*xbp_nm_report_hook)(void);
static int s_mode = -1; /* 0 off, 1 on (measured), 2 check, 3 native (always) */
static XbpNmStat *s_list;
static u32 s_fcw[16];
static u64 s_fcw_n[16], s_spare;
static u32 s_nfcw;
u32 xbp_nm_fcw_last = 0xffffffffu;
u64 *xbp_nm_fcw_hits = &s_spare;

void xbp_nm_fcw(u32 fcw)
{
    u32 i = 0;
    while (i < s_nfcw && s_fcw[i] != fcw) i++;
    if (i == s_nfcw && s_nfcw < 16u) s_fcw[s_nfcw++] = fcw;
    xbp_nm_fcw_last = fcw;
    xbp_nm_fcw_hits = i < 16u ? &s_fcw_n[i] : &s_spare;
    ++*xbp_nm_fcw_hits;
}

static u32 median(const u32 *v)
{
    u32 t[NX_CAL];
    memcpy(t, v, sizeof t);
    for (u32 i = 1; i < NX_CAL; i++)
        for (u32 j = i; j && t[j - 1] > t[j]; j--) {
            u32 s = t[j];
            t[j] = t[j - 1], t[j - 1] = s;
        }
    return t[NX_CAL / 2];
}

static void report(void)
{
    char *path = NULL;
    FILE *f = NULL;
    _dupenv_s(&path, NULL, "XBP_NM_REPORT");
    if (path && *path) fopen_s(&f, path, "w");
    free(path);
    char line[512];
    for (u32 i = 0; i < s_nfcw; i++) {
        snprintf(line, sizeof line, "native maths: x87 control word 0x%04x on %llu entries\n", s_fcw[i],
                 (unsigned long long)s_fcw_n[i]);
        port_log("%s", line);
        if (f) fputs(line, f);
    }
    for (XbpNmStat *m = s_list; m; m = m->next) {
        XbpNxStat *s = &m->s;
        u32 done = s->ncal[0] == NX_CAL && s->ncal[1] == NX_CAL;
        snprintf(line, sizeof line, "native maths: %08x %s: mode %d, %llu entries, %llu native, %llu checked, "
                 "%llu differences, pick %s, cycles native %u translated %u, refused fcw %llu stack %llu operand or "
                 "range %llu alias %llu memory %llu ticks %llu\n", s->addr, s->name, s_mode, (unsigned long long)s->calls,
                 (unsigned long long)s->native, (unsigned long long)s->checked, (unsigned long long)m->diffs,
                 s->pick == NX_PICK_NATIVE ? "native" : s->pick == NX_PICK_TX ? "translated" : "-",
                 done ? median(s->cyc[0]) : 0u, done ? median(s->cyc[1]) : 0u, (unsigned long long)s->why[NX_FCW],
                 (unsigned long long)s->why[NX_STACK], (unsigned long long)s->why[NX_OPERAND],
                 (unsigned long long)s->why[NX_RANGE], (unsigned long long)s->why[NX_MEMORY],
                 (unsigned long long)s->why[NX_TICKS]);
        port_log("%s", line);
        if (f) fputs(line, f);
    }
    if (f) fclose(f);
}

void xbp_nm_diff(XbpNmStat *m, u32 what, u32 got, u32 want)
{
    if (m->diffs++ < 20u)
        port_log("native maths: %08x differs from its translation at 0x%x: translated 0x%08x, native 0x%08x\n",
                 m->s.addr, what, got, want);
}

u32 xbp_nm_slow(XbpNmStat *m, u64 *t, int fallback)
{
    if (s_mode < 0) {
        char *e = NULL;
        _dupenv_s(&e, NULL, "XBP_NATIVE_MATH");
        s_mode = !e ? fallback : !strcmp(e, "off") ? 0 : !strcmp(e, "on") ? 1 : !strcmp(e, "check") ? 2
               : !strcmp(e, "native") ? 3 : fallback;
        free(e);
        xbp_nm_report_hook = report;
    }
    if (!m->s.linked) {
        m->s.linked = 1;
        m->next = s_list;
        s_list = m;
    }
    if (s_mode == 2) return NXR_CHECK;
    if (s_mode != 1) m->s.pick = s_mode == 3 ? NX_PICK_NATIVE : NX_PICK_TX;
    if (m->s.pick != NX_PICK_MEASURE) return m->s.pick == NX_PICK_NATIVE ? NXR_NATIVE : NXR_TX;
    *t = __rdtsc();
    return m->s.ncal[0] <= m->s.ncal[1] ? NXR_NATIVE_TIMED : NXR_TX_TIMED;
}
