/* D3DXLoadSurfaceFromMemory: an unfiltered A8 memory image and a LIN_A8
 * surface have the same byte representation. The SDK otherwise expands
 * every texel to four floats and converts it back through two row codecs.
 * Keep the translated body for any conversion, crop, alias or invalid call. */
#ifndef XBP_D3DX_UPLOAD_H
#define XBP_D3DX_UPLOAD_H
#include <string.h>
#include "xbp_d3d.h"

static int xbp_upload_a8(XbCpu *c)
{
    XbpTexInfo t;
    u32 dest = D3A(0), src = D3A(3), pitch = D3A(5), rect = D3A(7);
    if (!dest || !src || !rect || D3A(1) || D3A(2) || D3A(4) != 0x19 ||
        D3A(6) || D3A(8) != 1 || D3A(9)) return 0;
    if (!xbp_ram(dest, 24) || xbp_res_type(dest) != XR_SURF || !xbp_tex_info(dest, &t) ||
        t.fmt != 0x1f || !t.data || !t.w || !t.h || t.pitch < t.w || pitch < t.w ||
        t.h > XBP_RAM_SIZE / pitch || t.h > XBP_RAM_SIZE / t.pitch) return 0;
    if (!xbp_ram(rect, 16) || rd32(rect) || rd32(rect + 4) ||
        rd32(rect + 8) != t.w || rd32(rect + 12) != t.h) return 0;
    u32 in_bytes = (t.h - 1) * pitch + t.w, out_bytes = (t.h - 1) * t.pitch + t.w;
    const u8 *in = xbp_ram(src, in_bytes);
    u8 *out = xbp_ram(XBP_KSEG | t.data, out_bytes);
    if (!in || !out || ((uintptr_t)in < (uintptr_t)out + out_bytes &&
                        (uintptr_t)out < (uintptr_t)in + in_bytes)) return 0;
    if (pitch == t.w && t.pitch == t.w) xbp_dirty(out, in_bytes), memcpy(out, in, in_bytes);
    else for (u32 y = 0; y < t.h; ++y) xbp_dirty(out + y * t.pitch, t.w), memcpy(out + y * t.pitch, in + y * pitch, t.w);
    c->eax = 0;
    c->esp += 44; /* ten stdcall arguments and return PC */
    return 1;
}
#endif
