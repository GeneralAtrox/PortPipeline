/* SH-4 operand cache in RAM mode. A title enabling ORA can use 8 KiB of fast
 * workspace at 7c001000..7c002fff. Reserve on a Windows allocation boundary,
 * then commit only those two pages. Direct guest loads/stores need no hooks.
 * Call from the hardware startup in place of enabling RAM mode through CCR. */
#include <windows.h>
#include "platform.h"

int syMapOperandRam(void)
{
    static void *base;
    if (base) return 1;
    base = VirtualAlloc((void *)0x7c000000u, 0x3000u, MEM_RESERVE, PAGE_NOACCESS);
    if (!base || !VirtualAlloc((u8 *)base + 0x1000u, 0x2000u, MEM_COMMIT, PAGE_READWRITE)) {
        port_log("SH-4: cannot map operand RAM at 7c001000 (%lu)\n", GetLastError());
        if (base) VirtualFree(base, 0, MEM_RELEASE);
        base = NULL;
        return 0;
    }
    return 1;
}
