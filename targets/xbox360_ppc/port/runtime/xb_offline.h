/* XAM services used by Renegade Ops with a local profile and no Live access. */
#include "xb_listener.h"

static int offline_import(const XbImp *imp, const TcArgs *a, u64 *r3, f64 *f1)
{
    if (imp->ord == 537 && !a->r[0] && !a->r[1] && a->r[7]) {
        /* Populate the profile before signaling the caller's event. */
        TcArgs sync = *a;
        sync.s[0] = 0;
        if (!xam_call(imp, &sync, r3, f1)) return 0;
        if (!*r3) {
            xb_content_import(537, a, r3);
            *r3 = xb_overlapped_finish((u32)a->s[0], 0, 0);
        }
        return 1;
    }
    if (imp->ord == 490 && !a->r[0]) {   /* XamAlloc, normal memory */
        u32 block = xb_alloc_block((u32)a->r[1], 16);
        wr32((u32)a->r[2], block);
        *r3 = block ? 0 : XB_STATUS(0x8007000eu);
        return 1;
    }
    if (imp->ord == 492) {   /* XamFree */
        *r3 = !a->r[0] || xb_free_block((u32)a->r[0]) ? 0 : XB_STATUS(0x80070057u);
        return 1;
    }
    if ((imp->ord == 1164 || imp->ord == 1175)) return no_effect(imp, r3);   /* No microphone array. */
    /* Renegade Ops 82180664: XTitleServerCreateEnumerator requests the Live
     * server list. Offline it is empty. Other XAM enumerators are unrelated. */
    if (imp->ord == 590 && xb_caller(1) == XB_TITLE_SERVER_ENUM &&
        (u32)a->r[2] == 0x58039u && (u32)a->r[3] == 0x5803au) {
        *r3 = ERROR_NO_MORE_FILES;
        return 1;
    }
    /* Report a capacity that fits in the title's 32-bit free space check. */
    if (imp->ord == 606) {
        int handled = xam_call(imp, a, r3, f1) || xam2_call(imp, a, r3);
        if (handled && !*r3) wr64((u32)a->r[1] + 16, XB_CONTENT_FREE_BYTES);
        return handled;
    }
    return listener_import(imp, a, r3);
}
