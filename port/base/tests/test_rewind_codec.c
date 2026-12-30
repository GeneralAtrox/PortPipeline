/* Real save-state provider, independent of the synthetic rewind ring.
 * cl /DHITCH_NONE /std:c11 /W4 /WX /I"%BASE%" "%BASE%/tests/test_rewind_codec.c" "%BASE%/save_state.c" */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "save_state.h"

const PortConsole port_console = {.id = "test", .game = "test", .version = "test"};
u32 port_vblank_count(void) { return 678; }
static u8 ram[2u << 20];
static u32 marker;
static int save(SaveStateOut *out)
{
    return save_state_block(out, "ram", 1, ram, sizeof ram) &&
           save_state_block(out, "mark", 1, &marker, sizeof marker);
}
static int load(const SaveStateIn *in)
{
    u32 size, bytes;
    const u8 *mem = save_state_find(in, "ram", 1, &size);
    const u8 *p = save_state_find(in, "mark", 1, &bytes);
    assert(save_state_vblank(in) == 678 && mem && p && size == sizeof ram && bytes == sizeof marker);
    memcpy(ram, mem, size);
    memcpy(&marker, p, bytes);
    return 1;
}

int main(void)
{
    const SaveStateProvider provider = {NULL, save, load};
    save_state_provider(&provider);
    for (int noise = 0; noise <= 1; ++noise) {
        u32 seed = 123;
        for (size_t i = 0; i < sizeof ram; ++i) {
            seed = seed * 1664525u + 1013904223u;
            ram[i] = noise ? (u8)(seed >> 24) : (u8)i;
        }
        marker = 42;
        size_t bytes;
        SaveStateIn *s = save_state_rewind_snapshot(&bytes);
        assert(s && (noise || bytes < sizeof ram / 8));
        for (int pass = 0; pass < 2; ++pass) {
            memset(ram, 0, sizeof ram);
            marker = 0;
            assert(save_state_apply(s) && marker == 42);
            seed = 123;
            for (size_t i = 0; i < sizeof ram; ++i) {
                seed = seed * 1664525u + 1013904223u;
                assert(ram[i] == (noise ? (u8)(seed >> 24) : (u8)i));
            }
        }
        save_state_free(s);
    }
    puts("PASS: compressed and incompressible snapshots, repeat restore and block index");
    return 0;
}
