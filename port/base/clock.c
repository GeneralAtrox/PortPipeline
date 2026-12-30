/* The base's clock, command line and save files (Windows API): the same for every console. --fixed-clock is the
 * deterministic clock every headless replay runs on; a console's pacing loop (its wait for the next tick) moves it
 * through host_virt* and reads the phase through host_tick_phase. Moved whole from runtime/host.c. */
#include <stdio.h>
#include <string.h>
#include <windows.h>
#include "base.h"
#include "netplay.h"
#include "console.h"
#include "session.h"
#include "perf.h"
#include "play_hitch.h"

/* --fixed-clock: a virtual clock in units of 1/46,875,000 s (both 60 Hz and the 781,250 Hz TMU divide it). It only
 * moves when the game looks at it (a microsecond per look, so polling loops end) and at each vertical blank (to the
 * next 1/60 s boundary, without sleeping), so a run is the same every time and as fast as the host allows.
 * --fast-until N: the fixed clock until vertical blank N, then real time from the virtual time reached (the RTC keeps
 * the fixed date), to watch a scripted run from a late point without waiting through what comes before. */
#define VIRT_PER_LOOK (VIRT_HZ / 1000000u)
static int g_fixed_clock;
static int qa_midnight;
void qa_clock_epoch(void)
{
    host_set_fixed_clock(1);
    qa_midnight = 1;
}
static u64 g_virt, g_vblank_virt; /* the virtual time, and the last vertical blank's in its units */
static u32 g_fast_until;
static LARGE_INTEGER g_base, g_freq;

void host_set_fixed_clock(int on) { g_fixed_clock = on; }
int host_fixed_clock(void) { return g_fixed_clock; }
void host_set_fast_until(u32 vblank) { g_fast_until = vblank; }
u32 host_fast_until(void) { return g_fast_until; }

/* A stretch the player does not see (a game's hidden screens): the virtual clock from the time reached, so its frames
 * run without waiting, then real time again from where the virtual time got to. Nothing changes under
 * --fixed-clock. */
static int g_fast_stretch;
void host_fast_begin(void)
{
    if (g_fixed_clock) return;
    g_virt = host_ticks(VIRT_HZ);
    g_fixed_clock = g_fast_stretch = 1;
}

void host_fast_end(void)
{
    if (!g_fast_stretch) return;
    g_fixed_clock = g_fast_stretch = 0;
    QueryPerformanceCounter(&g_base);
}

static u64 ticks(u32 hz, int guest)
{
    LARGE_INTEGER now;
    if (g_fixed_clock) {
        g_virt += VIRT_PER_LOOK;
        return g_virt * hz / VIRT_HZ;
    }
    if (!g_freq.QuadPart) {
        QueryPerformanceFrequency(&g_freq);
        QueryPerformanceCounter(&g_base);
    }
    if (guest) now.QuadPart = port_speed_counter();
    else QueryPerformanceCounter(&now);
    /* Split before multiplying: a high-frequency guest counter can wrap the
     * intermediate product during a long accelerated session. */
    u64 elapsed = (u64)(now.QuadPart - g_base.QuadPart), freq = (u64)g_freq.QuadPart;
    return g_virt * hz / VIRT_HZ + elapsed / freq * hz + elapsed % freq * hz / freq;
}

u64 host_ticks(u32 hz) { return ticks(hz, 0); }
u64 port_guest_ticks(u32 hz) { return ticks(hz, 1); }

static void virtual_time(HostTime *t, u32 secs)
{
    t->year = 2000;
    t->month = 1;
    t->day = 1;
    t->hour = (u16)(qa_midnight ? secs / 3600u % 24u : 12u + secs / 3600u % 12u);
    t->minute = (u16)(secs / 60u % 60u);
    t->second = (u16)(secs % 60u);
    t->day_of_week = 6;
}

static void clock_time(HostTime *t)
{
    SYSTEMTIME s;
    /* A fixed date, Saturday 2000-01-01 12:00:00, plus the virtual time. A hidden fast stretch keeps the real date:
     * a file the game saves in it is stamped as on the console. */
    if ((g_fixed_clock && !g_fast_stretch) || g_fast_until) {
        u32 secs = g_fixed_clock ? (u32)(g_virt / VIRT_HZ) : (u32)host_ticks(1u);
        virtual_time(t, secs);
        return;
    }
    GetLocalTime(&s);
    t->year = s.wYear;
    t->month = s.wMonth;
    t->day = s.wDay;
    t->hour = s.wHour;
    t->minute = s.wMinute;
    t->second = s.wSecond;
    t->day_of_week = s.wDayOfWeek;
}

void host_local_time(HostTime *t)
{
    clock_time(t);
#ifdef DP_QA_BOUNDARY
    /* Vary the host input before recorded or network time replaces it.
     * Ordinary builds have no extra reads or branches. */
    char probe[16];
    if (GetEnvironmentVariableA("DP_BOUNDARY_PERTURB", probe, sizeof probe) == 5 && !strcmp(probe, "clock")) {
        static LONG reported;
        t->second = (u16)((t->second + 17u) % 60u);
        if (!InterlockedExchange(&reported, 1)) port_log("QA boundary: clock +17 seconds modulo 60\n");
    }
#endif
    /* Peers restore the virtual counter with the guest. Derive the entire RTC from it before
     * recording or replay, including timestamps written into a newly formatted VMU. */
    if (g_fixed_clock && np_current()) virtual_time(t, (u32)(g_virt / VIRT_HZ));
    session_time(t); /* recorded, or the replay's */
}

void host_sleep_ms(u32 ms) { Sleep(ms); }

/* The pacing loop (the console's wait for its next tick) moves the virtual clock through these. */
u64 *host_virt_ptr(void) { return &g_virt; }
/* Boundary k is floor(k * VIRT_HZ / hz). Its inverse must include the
 * rounded-down boundary itself. Split off seconds to bound both products. */
static u64 boundary(u64 virt, unsigned next)
{
    u32 hz = port_sim_hz();
    u64 fraction = virt % VIRT_HZ;
    u64 k = ((fraction + 1u) * hz - 1u) / VIRT_HZ;
    return virt - fraction + (k + next) * VIRT_HZ / hz;
}

void host_virt_to_tick(void) { g_virt = g_vblank_virt = boundary(g_virt, 1); }
void host_tick_real(void) { g_vblank_virt = port_guest_ticks(VIRT_HZ); }
/* A --fixed-clock rollback: the time and its last vertical blank together, so host_tick_phase stays right. */
void host_virt_restore(u64 virt)
{
    g_virt = virt;
    g_vblank_virt = boundary(virt, 0);
}
void host_clear_fixed(void) { g_fixed_clock = 0; }

u32 host_tick_phase(int look)
{
    u64 now = look || !g_fixed_clock ? port_guest_ticks(VIRT_HZ) : g_virt;
    u64 d = now > g_vblank_virt ? now - g_vblank_virt : 0u;
    u64 period = boundary(g_vblank_virt, 1) - boundary(g_vblank_virt, 0);
    return d >= period ? 65536u : (u32)(d * 65536u / period);
}


static int g_argc;
static char **g_argv;

void host_set_args(int argc, char **argv)
{
    g_argc = argc;
    g_argv = argv;
}

char *const *host_args(int *argc)
{
    *argc = g_argc;
    return g_argv;
}

/* The last one wins, as in main.c's parse: the host puts the saved settings before the command line. */
const char *host_arg(const char *name)
{
    const char *found = NULL;
    for (int i = 1; i + 1 < g_argc; i++)
        if (!strcmp(g_argv[i], name)) found = g_argv[i + 1];
    return found;
}

static char g_save_dir[MAX_PATH];

void host_set_save_dir(const char *dir) { strcpy_s(g_save_dir, sizeof g_save_dir, dir); }

/* The save file's path; 0 when saves are not kept (a --fixed-clock run without --save-dir). */
static int save_path(const char *name, char *path, u32 size)
{
    if (!g_save_dir[0]) {
        char exe[MAX_PATH], *slash;
        if (g_fixed_clock || !port_module_file_name(NULL, exe, sizeof exe)) return 0;
        slash = strrchr(exe, '\\');
        if (slash) *slash = '\0';
        sprintf_s(g_save_dir, sizeof g_save_dir, "%s\\data\\saves", slash ? exe : "."); /* host/host_data.cpp */
    }
    size_t n = strlen(name);
    int isolate = np_current() && (n < 8 || strcmp(name+n-8, ".netplay"));
    return sprintf_s(path, size, "%s\\%s%s", g_save_dir, name, isolate ? ".netplay" : "") > 0;
}

static int save_read(const char *name, void *buf, u32 size)
{
    char path[MAX_PATH];
    HANDLE f;
    DWORD got = 0;
    LARGE_INTEGER len;
    int ok;
    u64 began;
    if (!save_path(name, path, sizeof path)) return -1;
    u64 start = hitch_begin();
    began = perf_timer_begin();
    f = port_create_file(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { hitch_end(HT_FILE, start); return 0; }
    ok = GetFileSizeEx(f, &len) && len.QuadPart == size && ReadFile(f, buf, size, &got, NULL) && got == size;
    CloseHandle(f);
    perf_timer_end(PERF_T_FILE, began);
    hitch_end(HT_FILE, start);
    return ok;
}

/* A replay gets the save files the recorded run read; every read is recorded (session.c). */
int host_save_read(const char *name, void *buf, u32 size)
{
    int got = session_save_replayed(name, buf, size);
    if (got == -2) got = save_read(name, buf, size);
    session_save_read(name, buf, size, got);
    return got;
}

/* Creates every missing folder above PATH, from the top down (CreateDirectory makes only the last one). */
static void make_parents(const char *path)
{
    char dir[MAX_PATH];
    char *p;
    strcpy_s(dir, sizeof dir, path);
    for (p = dir; *p; p++) {
        if ((*p != '\\' && *p != '/') || p == dir || p[-1] == ':') continue;
        *p = '\0';
        port_create_directory(dir, NULL);
        *p = '\\';
    }
}

/* Written to NAME.new, then moved over NAME, so a crash mid-write leaves the old file whole. */
int host_save_write(const char *name, const void *buf, u32 size)
{
    char path[MAX_PATH], tmp[MAX_PATH + 4];
    HANDLE f;
    DWORD put = 0;
    int ok;
    if (np_silent()) return 1;
    if (!save_path(name, path, sizeof path)) return -1;
    u64 start = hitch_begin();
    make_parents(path);
    sprintf_s(tmp, sizeof tmp, "%s.new", path);
    f = port_create_file(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) { hitch_end(HT_FILE, start); return 0; }
    ok = WriteFile(f, buf, size, &put, NULL) && put == size && FlushFileBuffers(f);
    CloseHandle(f);
    ok = ok && port_move_file(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    hitch_end(HT_FILE, start);
    return ok;
}
