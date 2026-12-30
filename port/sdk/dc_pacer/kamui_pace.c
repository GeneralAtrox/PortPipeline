/* Verified one-word setter. Keep the requested interval for the host flip
 * and shorten only the guest countdown, as in the Lodoss clock package. */
#include "dc_native.h"

s32 kmSetWaitVsyncCount(s32 count);

u32 dc_kamui_pace(s32 count)
{
    u32 blanks = count > 0 ? dc_rate_blanks((u32)count) : (u32)count;
    wr32(KM_VSYNC_RELOAD, blanks - 1u);
    kmSetWaitVsyncCount(count);
    return 0;
}
