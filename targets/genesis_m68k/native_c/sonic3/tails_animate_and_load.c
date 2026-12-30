/* Which animation code of Tails is due: the usual one, or that of the two-player races */
#include "s3_piece.h"

enum { TWO_PLAYERS = 0xFFD8, ANIMATE = 0x01636A, LOAD_ART = 0x016756, ANIMATE_SMALL = 0x0167AC, LOAD_SMALL_ART = 0x016B2C };

void Tails_AnimateAndLoad(void)
{
    u32 races = test(2, gen_load(0xFFFF0000u | TWO_PLAYERS, 2));
    branches(12u, races, 8u);
    if (races) call(0x16362u, ANIMATE_SMALL);
    else call(0x1635Cu, ANIMATE);
    m68k.pc = races ? LOAD_SMALL_ART : LOAD_ART;
    gen_native_charge(10u);
}
