/* The check build's load-and-reserve (XB_SERIAL=1 check runs only; xb_serial.h).
 *
 * A guest spin lock can wait in a loop of lwarx / stwcx. with no call in it (Viva Pinata 821b3828 waits for -1 that way):
 * on a serial run such a loop never reaches a turn point, so the thread that holds the lock never runs again. The check
 * build compiles each generated file that loads with reservation with /FIxb_check_resv.h in place of /FItc_rt.h, and
 * this header routes tc_lwarx and tc_ldarx through xb_check_spin, which hands the turn on after the same thread has
 * loaded the same word with reservation and read the same value SERIAL_SPIN times in a row with no guest call between,
 * then loads again.
 *
 * Play builds never include it: tc_rt.h and the generated code are unchanged, and so is every object a play build makes.
 * Not covered: a spin on a plain load with no reservation and no call (none found so far). */
#ifndef XB_CHECK_RESV_H
#define XB_CHECK_RESV_H
#include "tc_rt.h"

int xb_check_spin(u32 a, u64 v);   /* 1: another thread had a turn, load again */

static __forceinline void xb_check_lwarx(u32 a, u32 z)
{
    (tc_lwarx)(a, z);
    if (xb_check_spin(a, (u32)tc_resv_v)) (tc_lwarx)(a, z);
}
static __forceinline void xb_check_ldarx(u32 a, u32 z)
{
    (tc_ldarx)(a, z);
    if (xb_check_spin(a, tc_resv_v)) (tc_ldarx)(a, z);
}
#define tc_lwarx(a, z) xb_check_lwarx(a, z)
#define tc_ldarx(a, z) xb_check_ldarx(a, z)
#endif
