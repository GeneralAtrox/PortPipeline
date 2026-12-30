/* One indexed byte per instruction, allocated only while callbacks are installed. */
#include "gen_hook.h"
#include <string.h>
#include "port_addon.h"
#include <gen_addons.inc>

GenWideState gen_wide, gen_pending;
const u8 *gen_extra_art[48];
GenWideView gen_view;
GenWideLatch gen_next_view;
u32 (*gen_side_tile)(int plane, int x, int y, u32 original);
void (*gen_wide_prepare)(const u8 *vsram);
const GenWideKeep *gen_wide_keep;
int (*gen_border)(GenBorderRow *rows, const u8 *vsram);
int gen_border_side;
static u32 cart_hash = EXPECTED, cart_size;
void gen_hook_cart(u32 hash, u32 bytes) { cart_hash = hash; cart_size = bytes; }
u32 gen_rom_hash(void) { return cart_hash; }
int gen_wide_enabled(void) { return gen_hook_count != 0 || gen_wide_prepare || gen_border; }

#ifndef GEN_NO_HOOKS
u32 gen_hook_count;
u8 *gen_pc_hooked;
#ifdef GEN_NATIVE_C
int gen_native_owns(u32 pc);
#else
#define gen_native_owns(pc) 0
#endif
static struct {
    const void *owner;
    GenHook enter;
    const u32 *pcs;
    unsigned n;
} hooks[PORT_ADDONS_MAX];

int gen_hook_add(const void *owner, const u32 *pcs, unsigned n, GenHook enter)
{
    unsigned slot = 0;
    if (!owner || !pcs || !n || !enter) return 0;
    while (slot < PORT_ADDONS_MAX && hooks[slot].owner) ++slot;
    if (slot == PORT_ADDONS_MAX) return 0;
    for (unsigned i = 0; i < n; ++i)
        if ((pcs[i] & 1) || pcs[i] >= cart_size || gen_native_owns(pcs[i]) ||
            (gen_pc_hooked && gen_pc_hooked[pcs[i] >> 1])) return 0;
    if (!gen_pc_hooked) gen_pc_hooked = calloc((cart_size + 1) >> 1, 1);
    if (!gen_pc_hooked) return 0;
    hooks[slot].owner = owner;
    hooks[slot].enter = enter;
    hooks[slot].pcs = pcs;
    hooks[slot].n = n;
    for (unsigned i = 0; i < n; ++i) gen_pc_hooked[pcs[i] >> 1] = (u8)(slot + 1);
    gen_hook_count += n;
    return 1;
}

void gen_hook_remove(const void *owner)
{
    if (!owner) return;
    for (unsigned j = 0; j < PORT_ADDONS_MAX; ++j) {
        if (hooks[j].owner != owner) continue;
        for (unsigned i = 0; i < hooks[j].n; ++i)
            gen_pc_hooked[hooks[j].pcs[i] >> 1] = 0;
        gen_hook_count -= hooks[j].n;
        memset(&hooks[j], 0, sizeof hooks[j]);
    }
    if (!gen_hook_count) {
        free(gen_pc_hooked);
        gen_pc_hooked = NULL;
    }
}

int gen_hook_enter(u32 pc)
{
    return hooks[gen_pc_hooked[pc >> 1] - 1].enter(pc);
}
#endif
