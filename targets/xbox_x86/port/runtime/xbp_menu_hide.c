/* Hides a menu entry the port cannot serve (game.json "hidden_menu_items", tools/xbp_hide_cfg.py). After the title's own
 * method that builds the page returns, the item and the controls that belong to it (its label and bar) get a zero flag
 * word: the title neither draws nor selects them, and the other items keep their order, wrap-around and focus. The
 * disc is not touched. A title without the key has no entries and nothing is hooked.
 *
 * Nearest existing: xbp_pace_kit.h's tick-rate pokes (game.json addresses written at a hooked entry); these write a
 * list's flag words after the method instead of one value before it. */
#include <string.h>
#include "xbp.h"
#include "xbp_hook.h"
#include "xbp_menu_hide.h"
#include "xbp_native_c.h"
#include "base.h"

#define HIDE_OWNER 0x48494445u
#define CHAIN_MAX 4096u /* a page holds tens of controls: a longer chain is not one */

/* Check the whole group before touching it. A different form layout must
 * never turn an expected label or bar into the next selectable item. */
static int field(u32 base, u32 offset, u32 *value)
{
    const u8 *p = base && base + offset >= base ? xbp_ram(base + offset, 4u) : NULL;
    if (!p) return 0;
    memcpy(value, p, 4u);
    return 1;
}

static int hide(const XbpHiddenItem *h, u32 page)
{
    u32 form, node;
    if (!field(page, h->form, &form) || !field(form, h->first, &node)) return 0;
    for (u32 n = 0; node && n < CHAIN_MAX; n++) {
        u32 vt, id;
        if (!field(node, 0, &vt)) break;
        if (vt == h->vt && field(node, h->id_off, &id) && id == h->id) {
            u32 group[XBP_HIDE_MAX_CHILDREN + 1u], flags, parent;
            group[0] = node;
            for (u32 k = 0; k < h->follow; k++) {
                if (!field(group[k], h->next, &group[k + 1u]) ||
                    !field(group[k + 1u], h->parent, &parent) || parent != node) return 0;
            }
            for (u32 k = 0; k <= h->follow; k++)
                if (!field(group[k], h->flags_off, &flags)) return 0;
            for (u32 k = 0; k <= h->follow; k++) wr32(group[k] + h->flags_off, 0);
            return 1;
        }
        if (!field(node, h->next, &node)) break;
    }
    return 0;
}

static void hide_around(XbCpu *c, u32 addr, XbpOrigFn orig, void *ctx)
{
    const XbpHiddenItem *h = (const XbpHiddenItem *)ctx;
    u32 page = c->ecx;
    (void)addr;
    orig(c);
    if (!hide(h, page)) port_log("xbox: menu item %u not found at %08x (%s)\n", h->id, page, h->why);
}

#ifdef XBP_NATIVE_C /* no hook: the call is compiled into the method itself (tools/xbp_hide_cfg.py) */
void xbp_menu_hide_now(u32 row, u32 page);
void xbp_menu_hide_now(u32 row, u32 page)
{
    const XbpHiddenItem *h = &xbp_hidden_items[row];
    if (!hide(h, page)) port_log("xbox: menu item %u not found at %08x (%s)\n", h->id, page, h->why);
}
#endif

void xbp_menu_hide_start(void)
{
    for (u32 i = 0; i < xbp_hidden_items_n; i++) {
        const XbpHiddenItem *h = &xbp_hidden_items[i];
#ifdef XBP_NATIVE_C
        if (!h->fn) continue;
#endif
        if (!xbp_hook_add(HIDE_OWNER, h->fn, NULL, NULL, hide_around, (void *)h))
            port_log("xbox: cannot hook %08x to hide menu item %u (%s)\n", h->fn, h->id, h->why);
    }
}
