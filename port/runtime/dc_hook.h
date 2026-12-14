/* Game-thread only. A typed around hook has the original C prototype and
 * can call Name_Retail directly. A site can have several observers, but
 * only one distinct around function. Owners are nonzero, stable IDs. */
#ifndef DC_HOOK_H
#define DC_HOOK_H
#include <stdint.h>
typedef void (*DcObserver)(uint32_t addr, void *ctx);
typedef void (*DcAround)(void);
typedef struct DcHookSite {
    uint32_t addr;
    unsigned head;
} DcHookSite;
int dc_hook_sites(DcHookSite *sites, unsigned count);
int dc_hook_add(unsigned owner, uint32_t addr, DcObserver pre, DcObserver post, DcAround around, void *ctx);
void dc_hook_remove(unsigned owner);
unsigned dc_hook_count(void);
DcAround dc_hook_enter(const DcHookSite *site);
void dc_hook_leave(const DcHookSite *site);
#endif
