/* A title's tick rate setting: game.json "tick_rate", made into C by tools/xbp_rate_cfg.py (the generated tables.c),
 * used by xbp_rate_toggle.h. A title without the setting has xbp_rate_hz 0 and empty tables: nothing runs. */
#ifndef XBP_RATE_H
#define XBP_RATE_H
#include "xbp.h"
#include "audio_rate.h"
#define XBOX_GPU_VERTEX_DEFAULT 1 /* Display > GPU vertex path in a play run until the player picks (tables.c, xbp_d3d_gv.h) */
enum { XBP_AT_ABS, XBP_AT_ARG, XBP_AT_ECX };
typedef struct XbpRatePoke {
    u32 fn, at, arg, off, size, value; /* at the entry of fn, write value (size 1 or 4) at the place `at` names */
    const char *why;
} XbpRatePoke;
typedef struct XbpRateWord {
    u32 fn, a, b; /* carry: after fn, [a] = change of [b]; hold: inside fn, [a] reads as at the last original-rate tick */
    const char *why;
} XbpRateWord;
extern const u32 xbp_rate_hz;      /* high rate (60, 120 or 144); 0: no setting */
extern const u32 xbp_rate_default; /* 1: doubled in a play run unless the player picks Original */
extern const XbpRatePoke xbp_rate_pokes[];
extern const XbpRateWord xbp_rate_carry[], xbp_rate_holds[];
extern const u32 xbp_rate_pokes_n, xbp_rate_carry_n, xbp_rate_holds_n;
extern u32 xbp_pace_hz;
u32 xbp_room_hz(int high);
extern const u32 XBP_NATIVE_HZ, xbp_rate_choices[];
u32 xbp_native_hz(void);
u32 xbp_sim_hz(void);
float xbp_sim_scale(void);
u32 xbp_sim_subtick(void);
const u32 *xbp_sim_rates(void); /* the rates --sim-hz takes for this title, 0 last */

/* Recover the exact slot from a floor-rounded clock, including after rewind. */
static inline u64 xbp_slot(u64 value, u32 units, u32 hz)
{
    return value / units * hz + ((value % units + 1u) * hz - 1u) / units;
}
static inline u64 xbp_boundary(u64 slot, u32 units, u32 hz)
{
    return slot / hz * units + slot % hz * units / hz;
}
static inline u32 xbp_span(u32 tick, u32 units, u32 hz, u32 blanks)
{
    u64 k = (u64)tick * blanks;
    return (u32)(xbp_boundary(k + blanks, units, hz) - xbp_boundary(k, units, hz));
}
/* DirectSound can pump between swaps. Recover sample phase from the
 * saved virtual clock instead of adding another rewind field. At the
 * rounded boundary itself use the full rational sample interval. */
static inline u64 xbp_audio_position(u64 virt, u32 units, u32 hz, u32 sample_hz)
{
    u64 tick = xbp_slot(virt, units, hz);
    if (!tick || xbp_boundary(tick, units, hz) != virt)
        return xbp_boundary(virt, sample_hz, units);
    unsigned carry = (unsigned)((tick - 1u) % hz * sample_hz % hz);
    return xbp_boundary(tick - 1u, sample_hz, hz) + port_tick_samples(sample_hz, hz, &carry);
}

/* For a title's native C (native_c/, tools/xbp_native_c.py): what the hooks do around a translated function. */
void xbp_rate_poke(u32 row, u32 at); /* at the function's entry: its poke row (from 0) at this address, as doubled or not */
int xbp_rate_for_room(void); /* before the first tick, observe the selection without advancing the state tape */
int xbp_rate_doubled(void); /* the doubled rate is running: for C whose own steps depend on it */
int xbp_rate_between(void); /* doubled, in a tick that lies between two of the original rate's */
int xbp_rate_carried(void); /* a carry row's step is the change of its whole-ms total */
int xbp_rate_held(u32 word, u32 *value); /* a hold row's word is held in this tick: value, at the last original-rate tick */
#endif
