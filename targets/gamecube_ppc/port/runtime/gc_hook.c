/* One indexed dispatch for both known and indirect translated calls. */
#include "gc.h"
#include "gc_hook.h"
#if __has_include("gc_native_c.h")
#include "gc_native_c.h"
#endif
#include "gc_direct_call.h"
#include "gc_gx_display.h"

typedef struct Hook {
    u32 owner, index;
    GcPreFn pre;
    GcPostFn post;
    GcAroundFn around;
    void *ctx;
} Hook;
static Hook hooks[256];
u32 gc_hook_count;
u16 *gc_fn_hooked;
GcSampleFn gc_dsp_sample_hook;
static u32 sample_owner;
GcStickFn gc_stick_hook;
static u32 stick_owner;
GcConfirmFn gc_confirm_hook;
static u32 confirm_owner;
GcPanelFn gc_panel_hook;
static u32 panel_owner;

int gc_panel_add(u32 owner, GcPanelFn fn)
{
    if (!owner || !fn || gc_panel_hook) return 0;
    gc_panel_hook = fn;
    panel_owner = owner;
    return 1;
}

int gc_confirm_add(u32 owner, GcConfirmFn fn)
{
    if (!owner || !fn || gc_confirm_hook) return 0;
    gc_confirm_hook = fn;
    confirm_owner = owner;
    return 1;
}

int gc_stick_add(u32 owner, GcStickFn fn)
{
    if (!owner || !fn || gc_stick_hook) return 0;
    gc_stick_hook = fn;
    stick_owner = owner;
    return 1;
}

int gc_dsp_sample_add(u32 owner, GcSampleFn fn)
{
    if (!owner || !fn || gc_dsp_sample_hook) return 0;
    gc_dsp_sample_hook = fn;
    sample_owner = owner;
    return 1;
}

int gc_hook_add(u32 owner, u32 addr, GcPreFn pre, GcPostFn post, GcAroundFn around, void *ctx)
{
#ifdef GC_NATIVE_C
    if (gc_is_native(addr)) return 0;
#endif
    if (!owner || !gc_fn_hooked || (!pre && !post && !around) || gc_hook_count == _countof(hooks)) return 0;
    for (u32 i = 0; i < gc_fn_count; i++) {
        const GcFn *f = &gc_fn_table[i];
        if (f->addr != addr) continue;
        if (gc_fn_hooked[i] || f->role || !f->fn) return 0;
        Hook h = {owner, i, pre, post, around, ctx};
        hooks[gc_hook_count] = h;
        gc_fn_hooked[i] = (u16)++gc_hook_count;
        gc_fn_traced[i] |= GC_TRACE_HOOK;
        return 1;
    }
    return 0;
}

void gc_hook_remove(u32 owner)
{
    for (u32 i = gc_hook_count; i--; ) {
        if (hooks[i].owner != owner) continue;
        gc_fn_hooked[hooks[i].index] = 0;
        gc_fn_traced[hooks[i].index] &= (u8)~GC_TRACE_HOOK;
        if (--gc_hook_count != i) {
            hooks[i] = hooks[gc_hook_count];
            gc_fn_hooked[hooks[i].index] = (u16)(i + 1);
        }
    }
    if (panel_owner == owner) gc_panel_hook = NULL, panel_owner = 0;
    if (confirm_owner == owner) gc_confirm_hook = NULL, confirm_owner = 0;
    if (stick_owner == owner) gc_stick_hook = NULL, stick_owner = 0;
    if (sample_owner == owner) gc_dsp_sample_hook = NULL, sample_owner = 0;
    gx_display_remove(owner);
}

/* Keep the post callback on this call's stack even if a nested call changes the table. */
int gc_hook_enter(u32 index, u32 target, const TcArgs *a, GcRet *o)
{
    Hook h = hooks[gc_fn_hooked[index] - 1];
    GcOrigFn orig = gc_fn_table[index].fn;
    if (h.pre) h.pre(target, a, h.ctx);
    if (h.around) h.around(target, a, o, orig, h.ctx);
    else if (h.post) orig(a, o);
    else return 0;
    if (h.post) h.post(target, a, o, h.ctx);
    return GC_ENTER_HANDLED;
}
