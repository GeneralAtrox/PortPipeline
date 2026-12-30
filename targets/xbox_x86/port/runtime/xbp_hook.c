/* Like gc_hook.c, indexed by translated table slot. No allocation on retail runs. */
#include <stdlib.h>
#include "xbp.h"
#include "xbp_hook.h"
#if __has_include("xbp_native_c.h")
#include "xbp_native_c.h"
#endif

typedef struct Hook {
    u32 owner, index;
    XbpPreFn pre;
    XbpPostFn post;
    XbpAroundFn around;
    void *ctx;
} Hook;

static Hook hooks[128];
u32 xbp_hook_count;
u8 *xbp_fn_hooked;
XbpTexFn xbp_tex_hook;
static u32 tex_owner;
u32 xbp_pads_owner;

int xbp_pads_add(u32 owner)
{
    if (!owner || xbp_pads_owner) return 0;
    xbp_pads_owner = owner;
    return 1;
}

int xbp_tex_hook_add(u32 owner, XbpTexFn fn)
{
    if (!owner || !fn || tex_owner) return 0;
    tex_owner = owner;
    xbp_tex_hook = fn;
    return 1;
}

int xbp_hook_add(u32 owner, u32 addr, XbpPreFn pre, XbpPostFn post, XbpAroundFn around, void *ctx)
{
#ifdef XBP_NATIVE_C
    if (xbp_is_native(addr)) return 0;
#endif
#ifdef XBP_SDK
    if (xbp_is_sdk(addr)) return 0;
#endif
    if (!owner || (!pre && !post && !around) || xbp_hook_count == _countof(hooks)) return 0;
    for (u32 i = 0; i < xbp_fn_count; i++) {
        const XbpFn *f = &xbp_fn_table[i];
        if (f->addr != addr) continue;
        if (f->role || !f->fn) return 0;
        if (!xbp_fn_hooked) xbp_fn_hooked = (u8 *)calloc(xbp_fn_count, 1);
        if (!xbp_fn_hooked || xbp_fn_hooked[i]) return 0;
        hooks[xbp_hook_count] = (Hook){owner, i, pre, post, around, ctx};
        xbp_fn_hooked[i] = (u8)++xbp_hook_count;
        return 1;
    }
    return 0;
}

void xbp_hook_remove(u32 owner)
{
    for (u32 i = xbp_hook_count; i--; ) {
        if (hooks[i].owner != owner) continue;
        xbp_fn_hooked[hooks[i].index] = 0;
        if (--xbp_hook_count != i) {
            hooks[i] = hooks[xbp_hook_count];
            xbp_fn_hooked[hooks[i].index] = (u8)(i + 1);
        }
    }
    if (tex_owner == owner) tex_owner = 0, xbp_tex_hook = NULL;
    if (xbp_pads_owner == owner) xbp_pads_owner = 0;
    xbp_disc_hook_remove(owner);
}

void xbp_hook_invoke(XbCpu *cpu, u32 index)
{
    /* Nested calls can change the table while this call is suspended. */
    Hook h = hooks[xbp_fn_hooked[index] - 1];
    const XbpFn *f = &xbp_fn_table[index];
    if (h.pre) h.pre(cpu, f->addr, h.ctx);
    if (h.around) h.around(cpu, f->addr, f->fn, h.ctx);
    else f->fn(cpu);
    if (h.post) h.post(cpu, f->addr, h.ctx);
}
