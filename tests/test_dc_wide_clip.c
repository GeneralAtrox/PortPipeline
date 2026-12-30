#include <stdio.h>
#include <string.h>
#include "platform.h"

int g_wide_cull_off;
static f32 aspect;
f32 port_widescreen(void) { return aspect; }

static u32 bits(f32 edge)
{
    u32 word;
    memcpy(&word, &edge, sizeof word);
    return word;
}

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "clip: %s\n", #x); return 1; } } while (0)

int main(void)
{
    u32 left = bits(0.0f), right = bits(639.0f);
    u32 at = (u32)(uintptr_t)&left;
    /* No partner read on the bypass paths. */
    aspect = 1.0f;
    CHECK(port_dc_wide_right(right, 0) == right);
    aspect = 0.75f;
    CHECK(port_dc_wide_right(right, 0) == right);
    aspect = 1.75f;
    g_wide_cull_off = 1;
    CHECK(port_dc_wide_right(right, 0) == right);
    g_wide_cull_off = 0;
    CHECK(port_dc_wide_left(left, (u32)(uintptr_t)&right) == bits(-240.0f));
    CHECK(port_dc_wide_right(right, at) == bits(880.0f)); /* includes centre 879.5 */
    CHECK(port_dc_wide_right(bits(640.0f), at) == bits(880.0f));
    CHECK(port_dc_wide_right(bits(644.0f), at) == bits(884.0f));
    CHECK(port_dc_wide_right(bits(638.0f), at) == bits(638.0f));
    aspect = 4.0f / 3.0f;
    CHECK(port_dc_wide_right(right, at) == bits(640.0f + 320.0f * (aspect - 1.0f)));
    left = bits(1.0f);
    CHECK(port_dc_wide_right(right, at) == right);
    return 0;
}
