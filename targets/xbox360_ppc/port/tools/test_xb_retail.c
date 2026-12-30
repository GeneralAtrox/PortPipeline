/* Standalone checks for guest paths that a real-clock replay can miss.
 * cl /W4 /WX /O2 test_xb_retail.c && test_xb_retail.exe */
#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

typedef uint32_t u32;
typedef uint64_t u64;
typedef double f64;
typedef struct { u64 r[8], s[8]; f64 f[13]; u32 sp[1]; } TcArgs;

static unsigned char memory[0x20000], *tc_base = memory;
static u32 rd32(u32 at)
{
    /* Viva's XUI triangle-list multiplier and intercept. */
    if (at == 0x82038118u) return 3;
    if (at == 0x8203811cu) return 0;
    return ((u32)memory[at] << 24) | ((u32)memory[at+1] << 16) |
           ((u32)memory[at+2] << 8) | memory[at+3];
}

static void wr32(u32 at, u32 v)
{
    for (unsigned i = 0; i < 4; ++i) memory[at+i] = (unsigned char)(v >> (24 - 8*i));
}

static u32 rd8(u32 p) { return memory[p]; }
static u32 tc_port_address(u32 p) { return p; }
static int guest_readable(u32 p, u32 n) { return p && p < sizeof memory && n <= sizeof memory - p; }
static u32 xb_alloc(u32 bytes) { assert(bytes <= 0x10000); return 0x10000; }
static void xb_stop(const char *kind, const char *reason, u32 code)
{
    fprintf(stderr, "%s %s %x\n", kind, reason, code);
    abort();
}
static u32 t_snap, s_fetch_dev, draws;
static u32 draw_index_at(u32 p, u32 i, u32 wide)
{
    return wide ? rd32(p + 4*i) : rd32(p + 2*i) >> 16;
}
static void draw_vertices(u32 prim, u32 n, u32 data, u32 stride)
{
    assert(prim == 4 && n == 3 && stride == 4 && s_fetch_dev == 0x280);
    assert(rd32(data) == 44 && rd32(data + 4) == 22 && rd32(data + 8) == 33);
    ++draws;
}

static u32 tc_sp = 0x9000;
static float rdf32(u32 p)
{
    union { u32 i; float f; } v;
    v.i = rd32(p);
    return v.f;
}
static void wrf32d(u32 p, f64 v)
{
    union { u32 i; float f; } b;
    b.f = (float)v;
    wr32(p, b.i);
}
static f64 tc_callf(u32 target, const TcArgs *args)
{
    assert(target == 0x820dc558 && args->sp[0] == tc_sp - 0xe0);
    float x = rdf32((u32)args->r[0]), y = rdf32((u32)args->r[1]);
    return 1.0 / (1 + x*x + y*y);
}

#define XB_D3D_STATES_2417 0x82755130u
#define xb_guest_override kameo
#include "../runtime/xb_guest_switch.h"
#undef xb_guest_override
#undef XB_D3D_STATES_2417
#include "../runtime/xb_d3d_indexed_up.h"

static int xb_lib_entry(u32 addr, const TcArgs *a, u64 *r3, f64 *f1)
{
    assert(addr == 0x8245ecb8 && a->r[4] == 3 && a->r[0] == 0x280 && !*f1);
    draw_indexed_up(a);
    *r3 = 0;
    return 1;
}
#define XB_D3D_STATES_3529 1
#include "../runtime/xb_guest_switch.h"

int main(void)
{
    u64 result = 0;
    f64 f = 0;
    TcArgs kernel = {{512, 256, 256, 14}, {0, 13}, {2, 1, 1, 0}, {0}};
    assert(kameo(0x820dc6a0, &kernel, &result, &f));
    float total = 0;
    for (unsigned j = 0; j < 13; ++j) total += rdf32(520 + 16*j);
    assert(total > 0.99999f && total < 1.00001f);
    assert(rdf32(512) == -4.0f / 256 && rdf32(512 + 16*12) == 4.0f / 256);
    assert(rdf32(520 + 16*6) > rdf32(520) && !rd32(512 + 16*13));
    f = 0;
    TcArgs a = {{4, 8, 12}, {0}, {0}, {0}};
    wr32(12, 32); wr32(32 + 0x44, 112); wr32(112 + 0x18, 156); wr32(156 + 12, 200);
    /* Each compressed triplet tests its own byte, absent groups and both
     * possible offsets of the last byte. Exercise the lazy cursor as well. */
    for (u32 mask = 0; mask < 4; ++mask) {
        wr32(4, 0); wr32(8, 0);
        memory[200] = (unsigned char)(0xa0 | mask);
        memory[201] = 0x60; memory[202] = 0xc0;
        const char *bits[] = {"101000000", "101000011", "101011000", "101000110"};
        for (unsigned i = 0; i < 9; ++i) {
            assert(kameo(0x822f9158, &a, &result, &f));
            assert(result == (u64)(bits[mask][i] - '0'));
            assert(rd32(8) == (i+1) % 9);
        }
        assert(rd32(4) == 201u + (mask == 3 ? 2u : mask != 0));
    }
    TcArgs draw = {{0x280, 4, 1, 3, 3, 0x500, 0, 0x600}, {4}, {0}, {0}};
    wr32(0x604, 22); wr32(0x608, 33); wr32(0x60c, 44);
    wr32(0x500, 0x00030001); wr32(0x504, 0x00020000);
    draw_indexed_up(&draw);
    wr32(0x300 + 12, 0x280);
    draw.r[0] = 0x300;
    draw.r[4] = 1;
    assert(xb_guest_override(0x824e3a58, &draw, &result, &f));
    assert(!result && draw.r[4] == 1 && draw.r[0] == 0x300);
    draw.r[0] = 0x280; draw.r[4] = 3; draw.r[6] = 1;
    wr32(0x500, 3); wr32(0x504, 1); wr32(0x508, 2);
    draw_indexed_up(&draw);
    assert(draws == 3);
    puts("Kameo all 36 switch cases, Viva XUI handoff and Full Auto 16/32-bit indexed draws passed");
    return 0;
}
