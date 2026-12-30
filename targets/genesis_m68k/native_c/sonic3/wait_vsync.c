/* Wait_VSync: until the interrupt has cleared the number of its routine. */
#include "s3_guest.h"

void Wait_VSync(void)
{
    u32 is_waiting;
    interrupts(0x1FA2, 0x2300);
    do {
        is_waiting = byte_at(0x1FA6, VINT_ROUTINE);
        RUN(0x1FA6, is_waiting ? 0x1FA6 : 0x1FAC, is_waiting ? 22u : 20u) tested(is_waiting, BYTE);
    } while (is_waiting);
    rts(0x1FAC);
}
