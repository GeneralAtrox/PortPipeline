/* Link with test_dc_tier1a.c and /DDC_TEST_PACER. The two setter variants
 * exercise real guest stores against a small in-memory driver. */
#include <assert.h>
#include <stdio.h>
#include "rate_options.h"
#define KM_VSYNC_RELOAD 0x30u
#define DC_SLOT_0 0x100u
#include "dc_pacer/kamui_pace.c"
#include "dc_pacer/kamui2_pace.c"

static u32 memory[1024];
static s32 request;
void wr32(u32 address, u32 value)
{
    assert(address < sizeof memory && !(address & 3u));
    memory[address / 4u] = value;
}
s32 kmSetWaitVsyncCount(s32 count)
{
    request = count;
    dc_rate_count(count > 0 ? (u32)count : 1u);
    return 0;
}

void dc_test_pacer(void)
{
    DcNativeC n = {1, NULL, NULL, 30, {30, 50, 60, 120, 144}, {0}, NULL};
    for (unsigned own = 30; own <= 60; own += 30) {
        n.hz = own;
        for (unsigned i = 0; i < 5; i++) {
            unsigned hz = n.choices[i], interval = 60 / own;
            if (hz < own) continue;
            for (int variant = 0; variant < 2; variant++) {
                unsigned ticks = 0, blanks = 0;
                port_rates.sim_hz = hz;
                assert(dc_rate_start(&n));
                for (unsigned frame = 1; frame <= 14400; frame++) {
                    unsigned passes = frame * hz / own - ticks;
                    for (unsigned j = 0; j < passes; j++) {
                        if (variant) {
                            assert(dc_kamui2_pace((s32)interval) == 0);
                            assert(memory[(DC_SLOT_0 + 0x7f4u) / 4] == interval - 1);
                        } else {
                            assert(dc_kamui_pace((s32)interval) == 0 && request == (s32)interval);
                            assert(memory[KM_VSYNC_RELOAD / 4] == dc_rate_blanks(interval) - 1);
                        }
                        assert(dc_rate_steps() == passes);
                        blanks += dc_rate_flip(interval);
                        ticks++;
                    }
                    assert(ticks == frame * hz / own && blanks == frame * interval && !dc_rate_between());
                }
            }
        }
    }
    dc_kamui_pace(0);
    assert(request == 0 && memory[KM_VSYNC_RELOAD / 4] == ~0u);
    dc_kamui2_pace(-2);
    assert(memory[(DC_SLOT_0 + 0x82cu) / 4] == 3 && memory[(DC_SLOT_0 + 0x7f4u) / 4] == 1);
    dc_kamui2_pace(0);
    assert(memory[(DC_SLOT_0 + 0x82cu) / 4] == 1 && memory[(DC_SLOT_0 + 0x7f4u) / 4] == ~0u);
    puts("Both Dreamcast setter variants passed at every supported rate");
}
