/* The disk representation is an observation stream, never a native stack.
 * Collapse consecutive reads of the same guest millisecond. A checkpoint
 * closes the current run so rewinding never edits an older prefix. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xbp_rewind_internal.h"
#include "xbp_net.h"
#include "save_state.h"

enum { MAX_TAPE = 256u << 20 };
typedef struct {
    u8 *data;
    u32 pos, capacity, repeat;
    u64 ms;
    int failed;
} Tape;
static Tape live, replay;
int xbp_state_active, xbp_state_loading, xbp_state_test;
/* The first place a replay left its recording: the tick, the event it made (bytes, 0 a clock read) and what the
 * recording held there (bytes, CLOCK a clock run, 0 its end). */
enum { CLOCK = 0xFFFFFFFFu };
static struct { u32 frame, want, found; int set; } miss;

static void missed(u32 want, u32 found)
{
    if (!miss.set) miss.frame = xbp_frame_number(), miss.want = want, miss.found = found, miss.set = 1;
    replay.failed = 1;
}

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
                missed(0, count >= 0x80000000u ? count & 0x7FFFFFFFu : 0);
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
        u32 found = 0;
        if (replay.repeat || !take(&found, sizeof found) || tag != found || !take(data, size)) {
            missed(size, replay.repeat || (found && found < 0x80000000u) ? CLOCK : found & 0x7FFFFFFFu);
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
    if (s->load && g_scrub_replaying) { /* the Scrubber's preview reads the live tape on from here, and leaves it as it is */
        replay = (Tape){.data = live.data, .capacity = live.pos};
        miss.set = 0;
        RW(replay.pos);
        RW(replay.failed);
        return;
    }
    RW(live.pos);
    RW(live.failed);
    live.repeat = 0;
}

void xbp_tape_preview_end(void) { replay = (Tape){0}; } /* the bytes are the live tape's */

const u8 *xbp_tape_data(u32 *size)
{
    flush_run();
    *size = live.pos;
    return live.failed ? NULL : live.data;
}

int xbp_tape_copy(const u8 *data, u32 size)
{
    miss.set = 0;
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

/* 64 KiB block sums of the machine at a save ("XB-SUMS"): a replay that reaches the tick with other memory names the
 * first block that differs, for --word-watch to pin the word. */
enum { SUM_BYTES = 65536u };
static u32 *sums, sums_n;

static u32 sum_block(const u8 *p)
{
    u64 h = 0x9E3779B97F4A7C15ull, w;
    for (u32 i = 0; i < SUM_BYTES; i += 8) memcpy(&w, p + i, 8), h = (h ^ w) * 0x100000001B3ull;
    return (u32)(h ^ h >> 32);
}

int xbp_state_sums_put(SaveStateOut *out, const u8 *memory, size_t bytes)
{
    u32 n = (u32)(bytes / SUM_BYTES), *v = (u32 *)malloc(n * sizeof *v);
    if (!v) return 0;
    for (u32 i = 0; i < n; ++i) v[i] = sum_block(memory + (size_t)i * SUM_BYTES);
    int ok = save_state_block(out, "XB-SUMS", 1, v, n * (u32)sizeof *v);
    free(v);
    return ok;
}

void xbp_state_sums_take(const SaveStateIn *in)
{
    u32 n = 0;
    const u8 *data = save_state_find(in, "XB-SUMS", 1, &n);
    free(sums);
    sums = NULL, sums_n = 0;
    if (data && n && (sums = (u32 *)malloc(n))) memcpy(sums, data, n), sums_n = n / 4u;
}

/* Why a load's replay did not verify, in the player's words (also the log's). memory: the replayed machine, or NULL. */
void xbp_state_explain(const u8 *memory, size_t bytes, u32 target, int busy, char *why, size_t n)
{
    static const char *const where[] = {"RAM", "page tables", "GPU registers"};
    if (miss.set && !miss.want)
        snprintf(why, n, "tick %u read the clock where the recording holds a %u-byte event", miss.frame, miss.found);
    else if (miss.set)
        snprintf(why, n, miss.found == CLOCK ? "tick %u made a %u-byte event where the recording holds clock reads" :
                 miss.found ? "tick %u made a %u-byte event where the recording holds a %u-byte one" :
                 "tick %u made a %u-byte event past the recording's end", miss.frame, miss.want, miss.found);
    else if (xbp_frame_number() != target)
        snprintf(why, n, "the replay fell out of step with the recording at tick %u of %u%s", xbp_frame_number(), target,
                 busy ? " (hard disk busy)" : "");
    else if (busy) snprintf(why, n, "the hard disk was still busy at tick %u", xbp_frame_number());
    else {
        u32 first = ~0u, count = 0;
        for (u32 i = 0; memory && i < sums_n && (size_t)(i + 1u) * SUM_BYTES <= bytes; ++i)
            if (sum_block(memory + (size_t)i * SUM_BYTES) != sums[i]) count++, first = first == ~0u ? i : first;
        if (first == ~0u) snprintf(why, n, "memory differs at tick %u", target);
        else {
            u64 at = (u64)first * SUM_BYTES;
            u32 r = at < XBP_RAM_SIZE ? 0 : at < 2ull * XBP_RAM_SIZE ? 1 : 2;
            snprintf(why, n, "memory differs at tick %u from %s +0x%llx (%u blocks of 64 KiB)", target, where[r],
                     (unsigned long long)(at - (u64)r * XBP_RAM_SIZE), count);
        }
    }
}
