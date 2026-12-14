/* The disk representation is an observation stream, never a native stack.
 * Collapse consecutive reads of the same guest millisecond. A checkpoint
 * closes the current run so rewinding never edits an older prefix. */
#include <stdlib.h>
#include <string.h>
#include "xbp_rewind_internal.h"
#include "xbp_net.h"

enum { MAX_TAPE = 256u << 20 };
typedef struct {
    u8 *data;
    u32 pos, capacity, repeat;
    u64 ms;
    int failed;
} Tape;
static Tape live, replay;
int xbp_state_active, xbp_state_loading, xbp_state_test;

static void append(const void *data, u32 size)
{
    if (live.failed) return;
    if (size > live.capacity - live.pos) {
        u32 cap = live.capacity ? live.capacity : 65536u;
        while (cap < MAX_TAPE && cap < live.pos + size) cap *= 2;
        u8 *p = cap >= live.pos + size ? realloc(live.data, cap) : NULL;
        if (!p) { live.failed = 1; return; }
        live.data = p;
        live.capacity = cap;
    }
    memcpy(live.data + live.pos, data, size);
    live.pos += size;
}

static int take(void *data, u32 size)
{
    if (replay.failed || size > replay.capacity - replay.pos) {
        replay.failed = 1;
        return 0;
    }
    memcpy(data, replay.data + replay.pos, size);
    replay.pos += size;
    return 1;
}

static void flush_run(void)
{
    if (!live.repeat) return;
    append(&live.repeat, sizeof live.repeat);
    append(&live.ms, sizeof live.ms);
    live.repeat = 0;
}

u64 xbp_state_ms(u64 value)
{
    if (xbp_state_loading) {
        u32 count = 0;
        if (!replay.repeat) {
            if (!take(&count, sizeof count) || !count || count >= 0x80000000u ||
                !take(&replay.ms, sizeof replay.ms)) {
                replay.failed = 1;
                return value;
            }
            replay.repeat = count;
        }
        --replay.repeat;
        return replay.ms;
    }
    if (live.ms != value || live.repeat == 0x7fffffffu) flush_run();
    live.ms = value;
    ++live.repeat;
    return value;
}

void xbp_state_event(void *data, u32 size)
{
    if (!xbp_state_active || xbp_net_active()) return;
    u32 tag = size | 0x80000000u;
    if (xbp_state_loading) {
        u32 found;
        if (replay.repeat || !take(&found, sizeof found) || tag != found || !take(data, size)) {
            replay.failed = 1;
            memset(data, 0, size);
        }
    } else {
        flush_run();
        append(&tag, sizeof tag);
        append(data, size);
    }
}

void xbp_state_cursor(RwState *s)
{
    if (!s->load) flush_run();
    RW(live.pos);
    RW(live.failed);
    live.repeat = 0;
}

const u8 *xbp_tape_data(u32 *size)
{
    flush_run();
    *size = live.pos;
    return live.failed ? NULL : live.data;
}

int xbp_tape_copy(const u8 *data, u32 size)
{
    if (!size || size > MAX_TAPE || !(replay.data = malloc(size))) return 0;
    memcpy(replay.data, data, size);
    replay.capacity = size;
    return 1;
}

int xbp_tape_done(void)
{
    if (replay.failed) return -1;
    return !replay.repeat && replay.pos == replay.capacity;
}

void xbp_tape_end(int commit)
{
    if (commit) {
        free(live.data);
        live = replay;
    } else free(replay.data);
    replay = (Tape){0};
}
