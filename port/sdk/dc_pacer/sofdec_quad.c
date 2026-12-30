/* B2 movie_quad_fit, Dynamite Cop. Quad fields at +36..+92.
 * The guest uses single-precision divides, including the 4:3 vertical fit. */
#include "dc_native.h"

u32 dc_sofdec_quad(u32 quad, s32 stretch)
{
    s32 w = (s32)rd32(quad + 36), h = (s32)rd32(quad + 40);
    f32 tw = (f32)(s32)rd32(quad + 44), th = (f32)(s32)rd32(quad + 48);
    f32 screen_w = rdf32(quad + 52), screen_h = rdf32(quad + 56);
    f32 x = 0, y = 0, width = screen_w, height = screen_h, u = 0, v = 0;
    f32 pixels = (f32)w, lines = (f32)h;

    if (stretch != 1) {
        if (w <= 320) {
            pixels = (f32)(s32)((u32)w - 1u);
            x = (screen_w - (f32)(s32)((u32)w * 2u)) / 2.0f;
            width = pixels * 2.0f;
            u = 0.25f / tw;
        } else if (w == 352) {
            pixels = 320.0f;
            u = 16.25f / tw;
        } else if (w <= 640) {
            x = (screen_w - pixels) / 2.0f;
            width = pixels;
        }

        if (h <= 240) {
            lines = (f32)(s32)((u32)h - 1u);
            y = (screen_h - (f32)(s32)((u32)h * 2u)) / 2.0f;
            height = lines * 2.0f;
            v = 0.25f / th;
        } else if (h > 320 && h <= 360) {
            lines = (f32)(h - 1);
            y = (screen_h - (f32)h * 4.0f / 3.0f) / 2.0f;
            height = lines * 4.0f / 3.0f;
            v = 0.375f / lines;
        } else if (h <= 480) {
            y = (screen_h - lines) / 2.0f;
            height = lines;
        }
    }
    wrf32(quad + 92, 1.0f / 65536.0f);
    wrf32(quad + 60, x);
    wrf32(quad + 64, y);
    wrf32(quad + 68, width);
    wrf32(quad + 72, height);
    wrf32(quad + 76, u);
    wrf32(quad + 80, v);
    wrf32(quad + 84, pixels / tw);
    wrf32(quad + 88, lines / th);
    return 88; /* final indexed store displacement in r0 */
}
