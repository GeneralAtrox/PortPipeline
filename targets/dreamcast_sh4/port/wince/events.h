/* Private CE event handles, independent of the host process. */
#ifndef DC_CE_EVENTS_H
#define DC_CE_EVENTS_H

#define CE_EVENT_BASE 0x200u
typedef struct { int open, manual, signalled; } CeEvent;
static CeEvent events[64];
#include "threads.h"

static u32 event_call(const CeImport *imp, const PortTcArgs *args)
{
    const u32 *r = args->r;
    if (!strcmp(imp->name, "ord_495")) { /* CreateEventW */
        if (r[0] || r[3]) return unsupported(imp, args);
        for (u32 i = 0; i < _countof(events); i++) {
            if (events[i].open) continue;
            events[i].open = 1;
            events[i].manual = r[1] != 0;
            events[i].signalled = r[2] != 0;
            return CE_EVENT_BASE + i;
        }
        ce_last_error = ERROR_NOT_ENOUGH_MEMORY;
        return 0;
    }
    CeEvent *e = &events[r[0] - CE_EVENT_BASE];
    if (!e->open) {
        ce_last_error = ERROR_INVALID_HANDLE;
        return !strcmp(imp->name, "ord_497") ? WAIT_FAILED : FALSE;
    }
    if (!strcmp(imp->name, "ord_553")) {
        e->open = 0;
        return TRUE;
    }
    if (!strcmp(imp->name, "ord_494") && (r[1] == 2 || r[1] == 3)) {
        e->signalled = r[1] == 3;
        return TRUE;
    }
    if (!strcmp(imp->name, "ord_497")) {
        if (!e->signalled && r[1]) wait_event(e, r[1]);
        if (e->signalled) {
            if (!e->manual) e->signalled = 0;
            return WAIT_OBJECT_0;
        }
        return WAIT_TIMEOUT;
    }
    return unsupported(imp, args);
}
#endif
