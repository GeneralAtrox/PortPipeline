/* The port's half of the lockstep check for a console whose game keeps its own frame counter and reads no timer the
 * port could replay (the Saturn; tools/lockstep_bizhawk.py runs the emulator, BizHawk, and compares). A frame ends at
 * the vertical blank where the spec's counter item (flag counter: the game's frame counter, the frame's label) has
 * moved; its state is the snapshot of the vertical blank before, as the emulator's half (lockstep_bizhawk.lua) takes
 * it. Each frame pairs with the emulator frame of the same label, searched forward from the next unpaired one; a frame
 * whose label the console never sampled (two game loops in one vertical blank, say) is traced unpaired (-1).
 *   --lockstep-spec FILE   the watch list (base/lockstep_spec.c, lockstep.c's header); it must name a counter item
 *   --lockstep FILE        the emulator's frames, "label on r l x y rtc jump key..": the pad (base buttons) and clock
 *                          (seconds from 1950) of the paired frame drive the port while it runs that frame
 *   --lockstep-trace FILE  one line per frame: "label emulator-frame word..", hex, "-" for a word not in guest RAM
 *   --lockstep-end exit    ends the run (exit code 0) once the drive's last frame is traced; "live" (default) plays on
 *   --lockstep-cover FILE  at exit, each guest function the run entered: "address first-trace-line" (coverage)
 *   --lockstep-watch W@N   logs each change of trace word W while trace lines N-1 and N are made, with the guest
 *                          function that was running (checked at each call and return, lsv_enter and lsv_leave)
 * The drive's jump field (counter mode) is the vertical blanks the frame lasted on the console; the trace's time items
 * show the port's. A port whose frames take more blanks than the console's is reported, not held to it: holding a blank
 * back stalls a game whose work waits on the blank (Saturn Bomberman, 2026-12-05).
 * A console calls lsv_init with its guest memory before the options, lsv_option for them, lsv_vblank at each vertical
 * blank before the game's handler, lsv_pad and lsv_time from its console_lockstep_* hooks, lsv_enter and lsv_leave
 * around each guest function while lsv_hook is set, and lsv_close at exit.
 *
 * Nearest existing: runtime/lockstep.c, the Dreamcast's (frames by the SDK timer it replays, and a counter mode); this
 * is the counter mode alone, with guest memory handed in, so it builds for any console. */
#include <stdlib.h>
#include <string.h>
#include "console.h"
#include "lockstep_vb.h"

#define MAX_WORDS 8192u
#define NO_WORD 0xffffffffu
#define PAIR_REACH 64u    /* emulator frames a label is looked for ahead of the last pairing */
#define COVER_CAP 65536u  /* functions the coverage holds (a power of two) */
#define WATCH_LOGS 200u
#define STACK_CAP 64u

int lsv_hook;
static LsSpec g_spec;
static FILE *g_trace;
static EmuFrame *g_emu;
static u32 g_nemu, g_ei, g_lines, g_label, g_paired_away;
static int g_on, g_drive, g_started, g_ended, g_end_exit;
static u32 g_snap[MAX_WORDS], g_snap_ok[MAX_WORDS], g_nwords;
static char g_cover_path[520];
static u32 *g_cover_fn, *g_cover_line, g_cover_n;
static u32 g_watch_word, g_watch_line, g_watching, g_watch_last, g_watch_had, g_watch_logs;
static u32 g_stack[2][STACK_CAP], g_depth[2];

void lsv_init(const LsMem *mem) { lockstep_spec_mem(mem); }

int lsv_option(const char *arg, const char *value)
{
    if (strncmp(arg, "--lockstep", 10) || !value) return 0;
    if (!strcmp(arg, "--lockstep-spec")) {
        if (!lockstep_spec_load(value, &g_spec) || !g_spec.counter) {
            port_log("lockstep: %s needs a counter item (the game's frame counter, flag counter)\n", value);
            exit(2);
        }
        g_on = 1;
    } else if (!strcmp(arg, "--lockstep-trace")) {
        if (fopen_s(&g_trace, value, "w") || !g_trace) {
            port_log("lockstep: cannot write %s\n", value);
            exit(2);
        }
        setvbuf(g_trace, NULL, _IOFBF, 1u << 20);
    } else if (!strcmp(arg, "--lockstep")) {
        g_nemu = lockstep_load_emu(value, &g_emu);
        g_drive = g_nemu != 0;
        if (!g_drive) exit(2);
    } else if (!strcmp(arg, "--lockstep-end")) {
        g_end_exit = !strcmp(value, "exit");
        if (!g_end_exit && strcmp(value, "live")) exit(2);
    } else if (!strcmp(arg, "--lockstep-cover")) {
        strncpy_s(g_cover_path, sizeof g_cover_path, value, _TRUNCATE);
        g_cover_fn = (u32 *)calloc(COVER_CAP, sizeof *g_cover_fn);
        g_cover_line = (u32 *)calloc(COVER_CAP, sizeof *g_cover_line);
        if (!g_cover_fn || !g_cover_line) exit(2);
        lsv_hook = 1;
    } else if (!strcmp(arg, "--lockstep-watch")) {
        if (sscanf_s(value, "%u@%u", &g_watch_word, &g_watch_line) != 2) exit(2);
        g_watching = 1;
        lsv_hook = 1;
    } else {
        return 0;
    }
    return 2;
}

/* Every watched word into g_snap, at the vertical blank. */
static void snap(void)
{
    u32 n = 0;
    for (u32 i = 0; i < g_spec.nitems; i++)
        for (u32 j = 0; j < g_spec.items[i].words && n < MAX_WORDS; j++, n++)
            g_snap_ok[n] = lockstep_item_word(&g_spec.items[i], j, &g_snap[n]) ? 0u : NO_WORD;
    g_nwords = n;
}

static void trace_frame(u32 label, s32 emu)
{
    if (!g_trace) return;
    fprintf(g_trace, "%08x %d", label, emu);
    for (u32 n = 0; n < g_nwords; n++) {
        if (g_snap_ok[n] != NO_WORD) fprintf(g_trace, " %08x", g_snap[n]);
        else fputs(" -", g_trace);
    }
    fputc('\n', g_trace);
    if (!(g_lines & 255u)) fflush(g_trace);
}

/* The emulator frame with the label, from the next unpaired one on; -1 if none has it (a label the console ran through
 * within one of its frames, or the port's frame before the emulator's first): the next frame may still pair. */
static s32 pair(u32 label)
{
    for (u32 m = g_ei; m < g_nemu && m < g_ei + PAIR_REACH; m++) {
        if (g_emu[m].label != label) continue;
        if (m != g_ei && g_paired_away++ < 20)
            port_log("lockstep: port frame %u (label %08x) pairs with emulator frame %u, not %u\n", g_lines, label, m, g_ei);
        g_ei = m;
        return (s32)m;
    }
    if (g_paired_away++ < 20) port_log("lockstep: port frame %u (label %08x): no emulator frame has it\n", g_lines, label);
    return -1;
}

static void frame_end(u32 label)
{
    s32 ei = -1;
    if (g_drive && !g_ended) ei = pair(label);
    trace_frame(label, ei);
    g_lines++;
    if (!g_drive || g_ended || ei < 0) return;
    if (g_ei + 1u < g_nemu) {
        g_ei++;
        return;
    }
    g_ended = 1;
    port_log("lockstep: the emulator frames end at port frame %u%s\n", g_lines, g_end_exit ? "" : "; live from here");
    if (g_end_exit) port_exit("the lockstep drive ended", 0);
}

void lsv_vblank(void)
{
    u32 n;
    if (!g_on || port_extra_drawing()) return;
    if (lockstep_item_word(g_spec.counter, 0, &n) && (!g_started || n != g_label)) {
        u32 label = g_label;
        g_label = n;
        if (g_started) frame_end(label);
        g_started = 1;
    }
    snap();
}

int lsv_pad(HostPad *pad)
{
    if (!g_drive || g_ended || port_extra_drawing()) return 0;
    const EmuFrame *e = &g_emu[g_ei];
    pad->buttons = e->on;
    pad->r = e->r;
    pad->l = e->l;
    pad->x = e->x;
    pad->y = e->y;
    return 1;
}

int lsv_time(HostTime *t)
{
    if (!g_drive || port_extra_drawing()) return 0;
    lockstep_rtc_date(g_emu[g_ei < g_nemu ? g_ei : g_nemu - 1u].rtc, t);
    return 1;
}

static void cover(u32 fn)
{
    u32 h = (fn >> 1) * 2654435761u & (COVER_CAP - 1u);
    while (g_cover_fn[h] && g_cover_fn[h] != fn) h = (h + 1u) & (COVER_CAP - 1u);
    if (g_cover_fn[h] || g_cover_n >= COVER_CAP - 1u) return;
    g_cover_fn[h] = fn;
    g_cover_line[h] = g_lines;
    g_cover_n++;
}

/* The watched word changed since the last check: the function that ran in between wrote it (the caller at a call,
 * the callee at its return; a DMA or the other CPU shows as whatever ran on this one). */
static void watch_check(int cpu, int leaving)
{
    u32 w, had = lockstep_trace_word(&g_spec, g_watch_word, &w);
    if (g_lines + 1u < g_watch_line || g_lines > g_watch_line) {
        g_watch_had = 0;
        return;
    }
    if (g_watch_had == had && (!had || w == g_watch_last)) return;
    if (g_watch_had && g_watch_logs++ < WATCH_LOGS) {
        u32 d = g_depth[cpu], fn = d ? g_stack[cpu][(d < STACK_CAP ? d : STACK_CAP) - 1u] : 0u;
        port_log("lockstep watch: line %u vb %u word %u %08x -> %s%08x in %08x cpu %d at %s\n", g_lines,
                 port_vblank_count(), g_watch_word, g_watch_last, had ? "" : "(gone) ", had ? w : 0u, fn, cpu,
                 leaving ? "its return" : "a call it makes");
    }
    g_watch_had = had;
    g_watch_last = w;
}

void lsv_enter(int cpu, u32 fn)
{
    cpu = cpu != 0;
    if (g_cover_fn) cover(fn);
    if (g_watching) watch_check(cpu, 0);
    if (g_depth[cpu] < STACK_CAP) g_stack[cpu][g_depth[cpu]] = fn;
    g_depth[cpu]++;
}

void lsv_leave(int cpu, u32 fn)
{
    (void)fn;
    cpu = cpu != 0;
    if (g_watching) watch_check(cpu, 1);
    if (g_depth[cpu]) g_depth[cpu]--;
}

void lsv_close(void)
{
    if (g_drive) port_log("lockstep: %u frames traced\n", g_lines);
    if (g_trace) fclose(g_trace);
    g_trace = NULL;
    if (g_cover_fn && g_cover_path[0]) {
        FILE *f = NULL;
        if (!fopen_s(&f, g_cover_path, "w") && f) {
            fprintf(f, "# functions entered %u, trace lines %u: address first-line\n", g_cover_n, g_lines);
            for (u32 h = 0; h < COVER_CAP; h++)
                if (g_cover_fn[h]) fprintf(f, "%08x %u\n", g_cover_fn[h], g_cover_line[h]);
            fclose(f);
        }
        g_cover_path[0] = 0;
    }
}
