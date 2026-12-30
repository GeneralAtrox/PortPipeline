/* One live ring with independent file and stdout cursors. A blocked launcher pipe cannot hold
 * up the game or the crash log. Replay tools link this file without SDL or the host. */
#include <windows.h>
#include <stdlib.h>
#include <direct.h>
#include <share.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "base.h"

FILE *g_port_log;
static char g_path[520];
static char g_early[2048]; /* port_log_early's lines, written again at the top of each log opened after them */
static size_t g_early_n;

const char *port_log_path(void) { return g_path; }

/* The log's folder, made if it is missing: a Start .bat that names logs\\play.log in a fresh folder lost a whole play
 * session's log (MechAssault try build 3, 2026-12-21: the folder was never made, _fsopen failed and nothing said so). */
static void make_folders(const char *path)
{
    char d[520];
    strncpy_s(d, sizeof d, path, _TRUNCATE);
    for (char *c = d + 1; *c; c++) {
        if ((*c != '\\' && *c != '/') || c[-1] == ':') continue;
        char k = *c;
        *c = 0;
        _mkdir(d); /* one that is there already fails harmlessly */
        *c = k;
    }
}

#define RING_SIZE (1u << 20)
#define CHUNK (64u << 10)
static char g_ring[RING_SIZE];
static SRWLOCK g_lock = SRWLOCK_INIT;
static CONDITION_VARIABLE g_wake = CONDITION_VARIABLE_INIT, g_drained = CONDITION_VARIABLE_INIT;
static u64 g_tail, g_offset;
static int g_async, g_stop;
typedef struct Sink {
    FILE *stream;
    HANDLE thread;
    u64 next, flushed, dropped;
} Sink;
static Sink g_file, g_pipe;

/* Live history needs the byte position including queued lines, without taking a CRT stream lock. */
u64 port_log_offset(void)
{
    if (!g_port_log) return 0;
    if (!g_async) return (u64)_ftelli64(g_port_log);
    AcquireSRWLockShared(&g_lock);
    u64 pos = g_offset;
    ReleaseSRWLockShared(&g_lock);
    return pos;
}

static size_t span(u64 at, size_t n)
{
    size_t left = RING_SIZE - (size_t)(at % RING_SIZE);
    return n < left ? n : left;
}

static DWORD WINAPI log_worker(void *arg)
{
    Sink *s = arg;
    char buf[CHUNK];
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    AcquireSRWLockExclusive(&g_lock);
    for (;;) {
        while (s->next == g_tail && !g_stop)
            SleepConditionVariableSRW(&g_wake, &g_lock, INFINITE, 0);
        if (s->next == g_tail) break;
        size_t n = (size_t)(g_tail - s->next);
        if (n > CHUNK) n = CHUNK;
        size_t first = span(s->next, n);
        memcpy(buf, g_ring + s->next % RING_SIZE, first);
        memcpy(buf + first, g_ring, n - first);
        u64 end = s->next += n, dropped = s->dropped;
        s->dropped = 0;
        ReleaseSRWLockExclusive(&g_lock);

        int marker = 0;
        if (dropped) marker = fprintf(s->stream, "[port_log: dropped %llu bytes during host I/O stall]\n", dropped);
        fwrite(buf, 1, n, s->stream);
        fflush(s->stream);

        AcquireSRWLockExclusive(&g_lock);
        if (s == &g_file && marker > 0) g_offset += (u64)marker + 1; /* CRLF */
        s->flushed = end;
        WakeAllConditionVariable(&g_drained);
    }
    ReleaseSRWLockExclusive(&g_lock);
    return 0;
}

/* On saturation preserve the newest output (in particular STOP, CRASH and END), discarding
 * only on the lagging destination. Skip through a newline so its tail resumes on a line. */
static void make_room(Sink *s, u64 end)
{
    if (!s->thread || end - s->next <= RING_SIZE) return;
    u64 at = end - RING_SIZE;
    while (at < g_tail && g_ring[(at - 1) % RING_SIZE] != '\n') ++at;
    if (s == &g_file) {
        g_offset -= at - s->next;
        for (u64 i = s->next; i < at; ++i) g_offset -= g_ring[i % RING_SIZE] == '\n';
    }
    s->dropped += at - s->next;
    s->next = at;
}

static void enqueue(const char *line, size_t n)
{
    size_t skipped = n > RING_SIZE ? n - RING_SIZE : 0;
    line += skipped;
    n -= skipped;
    size_t bytes = n;
    for (size_t i = 0; i < n; ++i) bytes += line[i] == '\n'; /* CRT text mode */
    AcquireSRWLockExclusive(&g_lock);
    g_file.dropped += skipped;
    g_pipe.dropped += skipped;
    make_room(&g_file, g_tail + n);
    make_room(&g_pipe, g_tail + n);
    size_t first = span(g_tail, n);
    memcpy(g_ring + g_tail % RING_SIZE, line, first);
    memcpy(g_ring, line + first, n - first);
    g_tail += n;
    g_offset += bytes;
    ReleaseSRWLockExclusive(&g_lock);
    WakeAllConditionVariable(&g_wake);
}

void port_log_flush(void)
{
    if (!g_async) {
        fflush(stdout);
        if (g_port_log) fflush(g_port_log);
        return;
    }
    AcquireSRWLockExclusive(&g_lock);
    u64 target = g_tail;
    while (g_file.thread && g_file.flushed < target)
        SleepConditionVariableSRW(&g_drained, &g_lock, INFINITE, 0);
    /* The durable copy is complete. A launcher that stopped reading must not hang a stop. */
    ULONGLONG until = GetTickCount64() + 2000;
    while (g_pipe.thread && g_pipe.flushed < target) {
        ULONGLONG now = GetTickCount64();
        if (now >= until) break;
        SleepConditionVariableSRW(&g_drained, &g_lock, (DWORD)(until - now), 0);
    }
    ReleaseSRWLockExclusive(&g_lock);
}

static void stop_writer(void)
{
    if (!g_async) return;
    port_log_flush();
    AcquireSRWLockExclusive(&g_lock);
    g_stop = 1;
    ReleaseSRWLockExclusive(&g_lock);
    WakeAllConditionVariable(&g_wake);
    if (g_file.thread) {
        WaitForSingleObject(g_file.thread, INFINITE);
        CloseHandle(g_file.thread);
    }
    if (g_pipe.thread) {
        while (WaitForSingleObject(g_pipe.thread, 50) == WAIT_TIMEOUT) CancelSynchronousIo(g_pipe.thread);
        CloseHandle(g_pipe.thread);
    }
    g_async = 0;
}

/* Some kits open the log before parsing their clock options. Use the process arguments,
 * as host_main does, without importing clock.c or host_main.cpp in standalone tools. */
static int scripted(void)
{
    int fixed = 0;
    for (int i = 1; i < __argc; ++i) {
        if (!strcmp(__argv[i], "--headless")) return 1;
        if (!strcmp(__argv[i], "--fixed-clock")) fixed = i + 1 == __argc || strcmp(__argv[i + 1], "0");
    }
    return fixed;
}

static void start_writer(void)
{
    static int registered;
    if (scripted()) return;
    if (!registered && atexit(stop_writer)) return;
    registered = 1;
    g_tail = 0;
    g_offset = g_port_log ? (u64)_ftelli64(g_port_log) : 0;
    g_stop = 0;
    g_file = (Sink){.stream = g_port_log};
    g_pipe = (Sink){.stream = stdout};
    if (g_port_log) g_file.thread = CreateThread(NULL, 0, log_worker, &g_file, 0, NULL);
    g_pipe.thread = CreateThread(NULL, 0, log_worker, &g_pipe, 0, NULL);
    g_async = 1;
    if (!g_pipe.thread || (g_port_log && !g_file.thread)) stop_writer();
}

void port_log_open(const char *path)
{
    stop_writer();
    if (g_port_log) fclose(g_port_log);
    strncpy_s(g_path, sizeof g_path, path, _TRUNCATE);
    g_port_log = _fsopen(path, "w", _SH_DENYWR); /* fopen_s would open it exclusively */
    if (!g_port_log && path[0]) make_folders(path), g_port_log = _fsopen(path, "w", _SH_DENYWR);
    if (!g_port_log && path[0]) fprintf(stderr, "port: cannot write the log %s: this run has no log\n", path);
    if (g_port_log && g_early_n) {
        fputs(g_early, g_port_log);
        fflush(g_port_log);
    }
    start_writer();
}

void port_log_early(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    port_log("%s", line);
    size_t n = strlen(line);
    if (g_early_n + n < sizeof g_early) {
        memcpy(g_early + g_early_n, line, n + 1);
        g_early_n += n;
    }
}

void port_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (!g_async) {
        vfprintf(stdout, fmt, ap);
        va_end(ap);
        if (g_port_log) {
            va_start(ap, fmt);
            vfprintf(g_port_log, fmt, ap);
            va_end(ap);
            fflush(g_port_log);
        }
        return;
    }
    char buf[2048], *line = buf;
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if ((size_t)n >= sizeof buf) {
        line = malloc((size_t)n + 1);
        if (!line) return;
        va_start(ap, fmt);
        int written = vsnprintf(line, (size_t)n + 1, fmt, ap);
        va_end(ap);
        if (written != n) { free(line); return; }
    }
    enqueue(line, (size_t)n);
    if (line != buf) free(line);
}
