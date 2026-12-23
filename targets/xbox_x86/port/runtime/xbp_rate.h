/* A title's tick rate setting: game.json "tick_rate", made into C by tools/xbp_rate_cfg.py (the generated tables.c),
 * used by xbp_rate_toggle.h. A title without the setting has xbp_rate_hz 0 and empty tables: nothing runs. */
#ifndef XBP_RATE_H
#define XBP_RATE_H
#include "xbp.h"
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
extern const u32 xbp_rate_hz;      /* the doubled rate, ticks a second (60 or 120); 0: no setting */
extern const u32 xbp_rate_default; /* 1: doubled in a play run unless the player picks Original */
extern const XbpRatePoke xbp_rate_pokes[];
extern const XbpRateWord xbp_rate_carry[], xbp_rate_holds[];
extern const u32 xbp_rate_pokes_n, xbp_rate_carry_n, xbp_rate_holds_n;
extern u32 xbp_pace_div; /* xbp_rate_toggle.h: 2 while a 60 tick title runs at 120 (half-blank slots), else 1 */
#endif
