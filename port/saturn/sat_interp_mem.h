/* Private memory accessors for sat_interp.c. */
#include "sat_wram.h"
/* --fallback check's pure mode: work RAM only, straight from the arrays, no bus, no interrupts, no calls out; anything
 * else (a hardware register, a BIOS service, a sleep, a fault, a runaway) makes the run not comparable */
static int g_pure, g_pure_bad;
/* Work RAM is RAM only through the SH-2's cached (a >> 29 == 0) and cache-through (1) regions: an address in another
 * region is not RAM, masked or not (Dragon Force's cache purge at 0021a190 writes 0 to (a & 0x1ffffff0) | 0x40000000
 * every 16 bytes: the associative purge, a no-op on the bus; folded onto 002c8000 it zeroed work RAM low in the check). */
static u8 *pure_at(u32 a, u32 size)
{
    u32 p = a & 0x1fffffffu;
    if (a >> 29 <= 1u && !(a & (size - 1u))) {
        if (p >> 24 == 6u || p >> 24 == 7u) return sat_ram_h() + (p & (SAT_WRAM_SIZE - 1u));
        if (p - SAT_WRAM_L_BASE < SAT_WRAM_SIZE) return sat_ram_l() + (p - SAT_WRAM_L_BASE);
    }
    g_pure_bad = 1;
    return NULL;
}
static u32 i_rd32(u32 a)
{
    u8 *q;
    if (!g_pure) return rd32(a);
    return (q = pure_at(a, 4u)) != NULL ? (u32)q[0] << 24 | (u32)q[1] << 16 | (u32)q[2] << 8 | q[3] : 0u;
}
static u16 i_rd16(u32 a)
{
    u8 *q;
    if (!g_pure) return rd16(a);
    return (q = pure_at(a, 2u)) != NULL ? (u16)(q[0] << 8 | q[1]) : (u16)0;
}
static u8 i_rd8(u32 a)
{
    u8 *q;
    if (!g_pure) return rd8(a);
    return (q = pure_at(a, 1u)) != NULL ? q[0] : (u8)0;
}
static void i_wr32(u32 a, u32 v)
{
    u8 *q;
    if (!g_pure) { wr32(a, v); return; }
    if (a >> 29 == 2u) return; /* the associative purge region: no memory changes (the bus's region 2 is a no-op) */
    if ((q = pure_at(a, 4u)) != NULL) q[0] = (u8)(v >> 24), q[1] = (u8)(v >> 16), q[2] = (u8)(v >> 8), q[3] = (u8)v;
}
static void i_wr16(u32 a, u16 v)
{
    u8 *q;
    if (!g_pure) { wr16(a, v); return; }
    if (a >> 29 == 2u) return; /* the associative purge region: no memory changes (the bus's region 2 is a no-op) */
    if ((q = pure_at(a, 2u)) != NULL) q[0] = (u8)(v >> 8), q[1] = (u8)v;
}
static void i_wr8(u32 a, u8 v)
{
    u8 *q;
    if (!g_pure) { wr8(a, v); return; }
    if (a >> 29 == 2u) return; /* the associative purge region: no memory changes (the bus's region 2 is a no-op) */
    if ((q = pure_at(a, 1u)) != NULL) q[0] = v;
}
/* code and pc-relative constants straight from RAM: translated code fetches neither, so these reads must not reach the
 * bus, whose read count drives the poll, interrupt and other-CPU heuristics (Dragon Force's movie ran a thousand vertical
 * blanks long while a shift ladder was interpreted, 2026-11-16) */
static const u8 *code_at(u32 a)
{
    u32 p = a & 0x1fffffffu;
    if (p >> 24 == 6u || p >> 24 == 7u) return sat_wram_h + (p & (SAT_WRAM_SIZE - 1u) & ~1u);
    if (p - SAT_WRAM_L_BASE < SAT_WRAM_SIZE) return sat_wram_l + ((p - SAT_WRAM_L_BASE) & ~1u);
    return NULL;
}
static u16 code16(u32 a)
{
    const u8 *q = code_at(a);
    return q ? (u16)(q[0] << 8 | q[1]) : i_rd16(a);
}
static u32 code32(u32 a) { return (u32)code16(a) << 16 | code16(a + 2u); }
#define rd32 i_rd32
#define rd16 i_rd16
#define rd8 i_rd8
#define wr32 i_wr32
#define wr16 i_wr16
#define wr8 i_wr8
