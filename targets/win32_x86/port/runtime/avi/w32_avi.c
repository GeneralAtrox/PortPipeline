/* This pack has no installed stream handlers. Report unsupported at open,
 * before guest audio starts. Never invent a handle, frame count or sample. */
#include "w32_packs.h"

u32 w_avi(WApi api,const u32 *a)
{
    switch (api) {
    case A_AVIFileInit: case A_AVIFileExit:
    case A_AVIFileRelease: case A_AVIStreamRelease: case A_ICLocate: return 0;
    case A_AVIFileOpenA:
        if (a[0]) wr32(a[0],0);
        return 0x80044065u; /* AVIERR_UNSUPPORTED */
    case A_AVIFileGetStream:
        if (a[1]) wr32(a[1],0);
        return 0x8004406au;
    case A_ICClose: case A_ICDecompress: case A_ICSendMessage: return UINT32_MAX;
    default: return 0x8004406au; /* AVIERR_BADPARAM */
    }
}
const WPack w_pack_avi={0};
