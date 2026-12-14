/* The BIOS' services, as the game reaches them: through function pointers the BIOS leaves in work RAM 0x06000300 and up.
 * No BIOS image runs here, so the pointers lead to native functions at made-up ROM addresses (0x00000e00..): tc_call
 * checks sat_bios_native before it reports a missing function. The game's code image has zeros in 0x06000000..0x060003ff,
 * so these words are the kit's. Services are added as the game is seen to use them (each one logged on first use). */
#include <stdint.h>
#include "sat.h"
#include "sat_sys.h"

enum { ROM = 0x00000e00u };
static u32 g_clock; /* the work-RAM word at 0x06000324: the clock mode the BIOS last set */
/* For SCU interrupts the kit dispatches the user handler directly from work RAM. Keep the system
 * override separate: clearing it restores normal dispatch (Saturn Bomberman, DMA-end 0x4b). */
static u32 g_system[0x80];

/* SYS_SETSINT / SYS_GETSINT use VBR + 4*Num. The BIOS accepts extended indices, including
 * 0x94 for the slave startup address (Sega Saturn Technical Bulletins, Using Two CPUs).
 * Bit 8 lets the master address the slave table. Never fold these onto master vectors. */
static int scu_dispatched(u32 vec)
{
    return !sat_cpu_id() && ((vec >= 0x40 && vec <= 0x4d) || (vec >= 0x50 && vec <= 0x5f));
}

static u32 system_slot(u32 vec)
{
    return (sat_cpu_id() ? 0x06000400u : 0x06000000u) + 4u * vec;
}

static u32 set_scu_vector(u32 vec, u32 handler, u32 c, u32 d)
{
    (void)c;
    (void)d;
    wr32(0x06000000u + 4u * (vec & 0xffu), handler);
    return 0;
}
static u32 get_scu_vector(u32 vec, u32 b, u32 c, u32 d)
{
    (void)b;
    (void)c;
    (void)d;
    return rd32(0x06000000u + 4u * (vec & 0xffu));
}
static u32 set_system_vector(u32 vec, u32 handler, u32 c, u32 d)
{
    (void)c;
    (void)d;
    if (scu_dispatched(vec)) g_system[vec] = handler;
    else wr32(system_slot(vec), handler);
    return 0;
}
static u32 get_system_vector(u32 vec, u32 b, u32 c, u32 d)
{
    (void)b;
    (void)c;
    (void)d;
    return scu_dispatched(vec) ? g_system[vec] : rd32(system_slot(vec));
}
static u32 set_clock(u32 mode, u32 b, u32 c, u32 d)
{
    (void)b;
    (void)c;
    (void)d;
    g_clock = mode;
    wr32(0x06000324u, mode);
    return 0;
}
/* SYS_CHGUIPR. The retail BIOS copies the 32 user interrupt priority
 * entries into its work area, with interrupts masked during the copy. */
static u32 set_priorities(u32 table, u32 b, u32 c, u32 d)
{
    (void)b;
    (void)c;
    (void)d;
    /* BIOS-internal reads must not trigger a guest polling turn mid-copy. */
    for (u32 i = 0; i < 128; i += 4) wr32(0x06000a80u + i, sat_dma_rd32(table + i));
    return 0x06000b00u;
}
static u32 set_scu_mask(u32 mask, u32 b, u32 c, u32 d)
{
    (void)b;
    (void)c;
    (void)d;
    sat_scu_set_ims(mask);
    return 0;
}
static u32 change_scu_mask(u32 keep, u32 set, u32 c, u32 d)
{
    u32 ims, ist;
    (void)c;
    (void)d;
    sat_scu_state(&ims, &ist);
    sat_scu_set_ims((ims & keep) | set);
    return 0;
}

typedef struct {
    u32 slot; /* the work-RAM word the game reads the service's address from */
    SatNative fn;
} Service;
static const Service k_services[] = {
    {0x06000300u, set_scu_vector},  {0x06000304u, get_scu_vector}, {0x06000310u, set_system_vector},
    {0x06000314u, get_system_vector}, {0x06000320u, set_clock},     {0x06000340u, set_scu_mask},
    {0x06000344u, change_scu_mask}, {0x06000280u, set_priorities},
};
enum { N = sizeof k_services / sizeof k_services[0] };

SatNative sat_bios_native(u32 addr)
{
    u32 i = (addr - ROM) / 4u;
    return addr >= ROM && i < N ? k_services[i].fn : sat_bup_native(addr);
}

void sat_bios_init(void)
{
    for (u32 i = 0; i < N; i++) wr32(k_services[i].slot, ROM + 4u * i);
    for (u32 i = 0; i < 0x80u; i++) g_system[i] = 0;
    wr32(0x06000324u, 0xffffffffu);
    sat_bup_init();
    (void)g_clock;
}

void sat_bios_state(SatSt *io) { sat_st(io, &g_clock, 4), sat_st(io, g_system, sizeof g_system); }
