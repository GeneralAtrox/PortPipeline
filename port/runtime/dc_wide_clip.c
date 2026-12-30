/* The Ninja library's 2D clip rectangle as its model and sprite culls see it in a wider frame (game.json wide_cull "sdk",
 * tools/dc_wide_sdk.py): the function's reads of L and R come here with the word they read and the address of the other
 * edge. Guest RAM is never written: the library's other readers of the rectangle keep the 640x480 screen.
 *
 * The screen is the frame's middle, so a frame k times as wide shows 320 * (k - 1) more pixels on each side, and each edge
 * moves out by that. The frame's shape is asked at each read, so a new aspect or window size counts from the next model or sprite.
 * A rectangle that does not span the screen (a split view, a window) keeps its edges, and so does everything at 4:3.
 *
 * Nearest existing: base/present_wide.c port_wide_cull_begin - grows a W, H, X, Y viewport in guest RAM for one call. */
#include <string.h>
#include "platform.h"

#define SCREEN_LAST 639.0f /* njInitSystem's R for the 640-pixel screen; its L is 0 */
#define SCREEN_WIDTH 640.0f /* the boundary beyond Ninja's last pixel */
#define SCREEN_HALF 320.0f

extern int g_wide_cull_off; /* base/present_wide.c: --wide-check-cull-off, the cull oracle's 4:3 run */

static f32 edge_value(u32 bits)
{
    f32 value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

/* How far each edge moves out: 0 at 4:3 and with the cull oracle's switch. */
static f32 extra_side(void)
{
    f32 k = port_widescreen();
    return g_wide_cull_off || !(k > 1.0f) ? 0.0f : SCREEN_HALF * (k - 1.0f);
}

static int spans_screen(u32 left, u32 right)
{
    return edge_value(left) <= 0.0f && edge_value(right) >= SCREEN_LAST;
}

u32 port_dc_wide_left(u32 left, u32 right_at)
{
    f32 extra = extra_side(), edge;
    if (extra == 0.0f || !spans_screen(left, *(const u32 *)(uintptr_t)right_at)) return left;
    edge = edge_value(left) - extra;
    memcpy(&left, &edge, sizeof left);
    return left;
}

u32 port_dc_wide_right(u32 right, u32 left_at)
{
    f32 extra = extra_side(), edge;
    if (extra == 0.0f || !spans_screen(*(const u32 *)(uintptr_t)left_at, right)) return right;
    edge = edge_value(right);
    edge = (edge < SCREEN_WIDTH ? SCREEN_WIDTH : edge) + extra;
    memcpy(&right, &edge, sizeof right);
    return right;
}
