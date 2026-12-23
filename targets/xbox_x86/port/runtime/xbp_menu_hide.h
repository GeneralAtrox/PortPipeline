/* A title's hidden menu items: game.json "hidden_menu_items", made into C by tools/xbp_hide_cfg.py (the generated
 * tables.c), applied by xbp_menu_hide.c. A title without the key has an empty table: nothing runs. */
#ifndef XBP_MENU_HIDE_H
#define XBP_MENU_HIDE_H
#include "xbp.h"
#define XBP_HIDE_MAX_CHILDREN 16u
typedef struct XbpHiddenItem {
    u32 fn;        /* a method of the page (`this` in ecx): after it returns the item is hidden */
    u32 form;      /* [this + form] is the page's form object */
    u32 first;     /* [form + first] is its first control */
    u32 next;      /* [control + next] is the next control of the chain, 0 at the end */
    u32 vt;        /* the item's vtable */
    u32 id_off, id;/* the item is the control whose [control + id_off] is id */
    u32 flags_off; /* the flag word cleared on the item and on the `follow` controls after it */
    u32 follow;    /* number of immediately following child controls */
    u32 parent;    /* [child + parent] must point back to the matched item */
    const char *why;
} XbpHiddenItem;
extern const XbpHiddenItem xbp_hidden_items[];
extern const u32 xbp_hidden_items_n;
#endif
