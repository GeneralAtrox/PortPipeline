/* Generated readable and translator entries share these typed call sites.
 * Binding is cold. Each call checks just its own head, including direct calls. */
#include "dc_hook.h"
#if __has_include("port_config.h")
#include "port_config.h"
#endif
#ifdef PORT_DC_NATIVE_C
#include "dc_native_c.h"
#endif

typedef struct Hook {
    unsigned owner, next;
    DcObserver pre, post;
    DcAround around;
    void *ctx;
} Hook;

static Hook hooks[257]; /* zero is the end of a list */
static DcHookSite *table;
static unsigned length, active;

int dc_hook_sites(DcHookSite *sites, unsigned count)
{
    if (table) return sites == table && count == length;
    if (!sites || !count) return 0;
    for (unsigned i = 0; i < count; i++) {
        if (!sites[i].addr || sites[i].head || (i && sites[i-1].addr >= sites[i].addr)) return 0;
#ifdef PORT_DC_NATIVE_C
        if (dc_native_c_contains(sites[i].addr)) return 0;
#endif
    }
    table = sites;
    length = count;
    return 1;
}

int dc_hook_add(unsigned owner, uint32_t addr, DcObserver pre, DcObserver post, DcAround around, void *ctx)
{
    unsigned lo = 0, hi = length;
#ifdef PORT_DC_NATIVE_C
    if (dc_native_c_contains(addr)) return 0;
#endif
    if (!owner || (!pre && !post && !around)) return 0;
    while (lo < hi) {
        unsigned mid = lo + (hi - lo) / 2;
        if (table[mid].addr < addr) lo = mid + 1;
        else hi = mid;
    }
    if (lo == length || table[lo].addr != addr) return 0;
    unsigned *link = &table[lo].head;
    while (*link) {
        Hook *h = &hooks[*link];
        if (h->owner == owner || (around && h->around && h->around != around)) return 0;
        link = &h->next;
    }
    for (unsigned i = 1; i < sizeof hooks / sizeof hooks[0]; i++) {
        if (hooks[i].owner) continue;
        Hook h = {owner, 0, pre, post, around, ctx};
        hooks[i] = h;
        *link = i;
        active++;
        return 1;
    }
    return 0;
}

void dc_hook_remove(unsigned owner)
{
    for (unsigned i = 0; i < length; i++) {
        unsigned *link = &table[i].head;
        while (*link) {
            Hook *h = &hooks[*link];
            if (h->owner == owner) {
                *link = h->next;
                h->owner = 0;
                active--;
            } else link = &h->next;
        }
    }
}

unsigned dc_hook_count(void) { return active; }

DcAround dc_hook_enter(const DcHookSite *site)
{
    DcAround fn = 0;
    for (unsigned k = site->head; k; k = hooks[k].next) {
        Hook *h = &hooks[k];
        if (h->pre) h->pre(site->addr, h->ctx);
        if (h->around) fn = h->around;
    }
    return fn;
}

void dc_hook_leave(const DcHookSite *site)
{
    for (unsigned k = site->head; k; k = hooks[k].next)
        if (hooks[k].post) hooks[k].post(site->addr, hooks[k].ctx);
}
