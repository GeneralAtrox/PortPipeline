/* Exercise the real XAM content path with a bounded guest memory and private save directory. */
#include <windows.h>
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include "xb.h"

static u8 memory[65536];
u8 *tc_base = memory;
static unsigned signals;

int xb_mem_readable(u32 p, u32 size) { return p && p < sizeof memory && size <= sizeof memory - p; }
void xb_mem_host_write(u32 p, u32 size, int begin) { (void)begin; assert(xb_mem_readable(p, size)); }
void xb_stop(const char *kind, const char *detail, u32 value) { (void)kind; (void)detail; (void)value; abort(); }
void port_log(const char *fmt, ...) { (void)fmt; }
const char *host_arg(const char *name) { (void)name; return NULL; }
u32 xb_token_new(void) { abort(); }

enum { SETTINGS = 128, DATA = 2048, OVERLAPPED_AT = 32 };

void xb_token_set_event(u32 token)
{
    assert(token == 123 && rd32(OVERLAPPED_AT) != ERROR_IO_PENDING);
    ++signals;
}

static void fill(u32 count)
{
    for (u32 i = 0; i < count; ++i) {
        u32 s = SETTINGS + i * 40;
        wr32(s + 16, 0x63e83fffu - i % 3);
        wr8(s + 24, 6);
        wr32(s + 32, 1000);
        wr32(s + 36, DATA + 1000 * i);
        memset(memory + DATA + 1000 * i, (int)i + 1, 1000);
    }
}

static void check_slot(u32 slot, u8 expected)
{
    u32 s = SETTINGS + slot * 40, p = rd32(s + 36);
    memset(memory + p, 0, 1000);
    wr32(s + 32, 0);
    xb_profile_load(s);
    assert(rd32(s) == 2 && rd32(s + 32) == 1000);
    for (u32 i = 0; i < 1000; ++i) assert(memory[p + i] == expected);
}

static void run(u32 count, u32 ptr, u32 ov, u32 expected)
{
    TcArgs a = {0};
    u64 result = ~0ull;
    a.r[2] = count;
    a.r[3] = ptr;
    a.r[4] = ov;
    signals = 0;
    wr32(OVERLAPPED_AT, ERROR_IO_PENDING);
    wr32(OVERLAPPED_AT + 12, 123);
    assert(xb_content_import(538, &a, &result));
    if (ov == OVERLAPPED_AT) {
        assert(signals == 1 && result == ERROR_IO_PENDING);
        assert(rd32(ov) == expected && !rd32(ov + 4));
        assert(rd32(ov + 24) == (expected ? 0x80070000u | expected : 0));
    } else assert(!signals && result == expected);
}

int main(void)
{
    assert(getenv("XB_SAVE_DIR"));
    fill(1);
    run(1, SETTINGS, 0, 0);
    check_slot(0, 1);
    fill(3);
    run(3, SETTINGS, OVERLAPPED_AT, 0);
    for (u32 i = 0; i < 3; ++i) check_slot(i, (u8)(i + 1));
    fill(32);
    run(32, SETTINGS, 0, 0);
    check_slot(0, 31);
    check_slot(1, 32);
    check_slot(2, 30);
    fill(3);
    run(0, SETTINGS, 0, ERROR_INVALID_PARAMETER);
    run(33, SETTINGS, 0, ERROR_INVALID_PARAMETER);
    run(~0u, SETTINGS, 0, ERROR_INVALID_PARAMETER);
    run(1, 0, 0, ERROR_INVALID_PARAMETER);
    run(3, sizeof memory - 40, OVERLAPPED_AT, ERROR_INVALID_PARAMETER);
    run(1, ~15u, 0, ERROR_INVALID_PARAMETER);
    run(1, SETTINGS, sizeof memory - 16, ERROR_INVALID_PARAMETER);
    wr8(SETTINGS + 24, 4);
    run(1, SETTINGS, 0, ERROR_INVALID_PARAMETER);
    fill(3);
    u32 last = SETTINGS + 2 * 40;
    wr32(last + 36, 0);
    run(3, SETTINGS, OVERLAPPED_AT, ERROR_INVALID_PARAMETER);
    wr32(last + 36, sizeof memory - 999);
    run(3, SETTINGS, 0, ERROR_INVALID_PARAMETER);
    fill(3);
    wr32(last + 32, 1001);
    run(3, SETTINGS, 0, ERROR_INVALID_PARAMETER);
    fill(3);
    wr32(last + 16, 0);
    run(3, SETTINGS, 0, ERROR_INVALID_PARAMETER);
    check_slot(0, 31); /* Invalid last slot did not truncate an earlier record. */
    return 0;
}
