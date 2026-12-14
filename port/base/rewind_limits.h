/* One active gameplay provider per process. Budget retained checkpoint
 * payload (including texture estimates) separately from the visual ring.
 * A valid DP_REWIND_MB also opts in when there is no saved preference. */
#ifndef PORT_REWIND_LIMITS_H
#define PORT_REWIND_LIMITS_H
#include <stdlib.h>
#include <windows.h>
/* Delta providers still need one undo link per second. */
enum { REWIND_SECONDS = 60, REWIND_RECENT_SECONDS = 15, REWIND_SLOTS = REWIND_SECONDS + 1,
       REWIND_MAX_MB = 1024, REWIND_LONGEST = 300 };
static inline unsigned long rewind_override_mb(void)
{
    char value[16], *end;
    DWORD n = GetEnvironmentVariableA("DP_REWIND_MB", value, sizeof value);
    if (n && n < sizeof value) {
        if (value[0] < '0' || value[0] > '9') return 0;
        unsigned long mb = strtoul(value, &end, 10);
        if (!*end && mb >= 64 && mb <= REWIND_MAX_MB) return mb;
    }
    return 0;
}
/* Keep the legacy fixed-ring API available to standalone console builds. */
static inline unsigned rewind_points(unsigned seconds)
{
    return seconds <= REWIND_RECENT_SECONDS ? seconds + 1 :
           REWIND_RECENT_SECONDS + 1 + (seconds - REWIND_RECENT_SECONDS + 1) / 2;
}

static inline size_t rewind_window_budget(unsigned seconds)
{
    unsigned long override = rewind_override_mb();
    if (override) return (size_t)override << 20;
    /* Bound GPU snapshots as well as heap allocations. Only charge slots
     * actually populated. Leave address space for the game on x86. */
    unsigned mb = seconds <= 15 ? 1280 : seconds <= 30 ? 1536 :
                  seconds <= 60 ? 2048 : seconds <= 120 ? 3072 : 4096;
#ifndef _WIN64
    if (mb > 768) mb = 768;
#endif
    return (size_t)mb << 20;
}

static inline size_t rewind_budget(void)
{
    unsigned long mb = rewind_override_mb();
    return (size_t)(mb ? mb : REWIND_MAX_MB) << 20;
}
#endif
