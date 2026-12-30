/* Calls through import slots (xb_kernel.h). The judge's image holds 0x80000000 | k in the k-th slot
   (tools/catalog_inputs.py), so the call record names the import on both sides. In a port build (W32_PORT=1) an import
   nobody has written stops the program with its name (WS/import_names.c) on stderr: no message box, no guessed result. */
#include "xb_rt.h"

#ifdef W32_PORT
#include "w32.h"

/* The generated table never changes, so remember where each slot was. */
static u32 slot_index(u32 slot)
{
    static u32 cache[1024];
    u32 *known=cache+((slot>>2)&1023);
    const WImport *row=w_imports(*known);
    if (row && row->slot==slot) return *known;
    for (u32 i=0;i<w_imports_count;++i) if (w_imports(i)->slot==slot) return *known=i;
    return w_imports_count;
}

void xb_import(XbCpu *c, u32 slot, u32 site)
{
    u32 i=slot_index(slot);
    if (i<w_imports_count) {
        u32 token=rd32(slot);
        if (token!=(0x80000000u|i)) {
            const WImport *r=w_imports(i);
            u32 h=r->hmod ? rd32(r->hmod) : 0;
            if (!h || h!=w_module(r->dll) || !token || token!=w_export(h,r->name))
                w_fail("changed IAT slot",slot);
        }
        w_invoke(c,token,site);
        return;
    }
    w_thread->site=site; w_thread->token=slot;
    w_fail("unknown IAT slot",slot);
}

void xb_trap(XbCpu *c, u32 addr, u32 kind)
{
    (void)c;
    w_thread->token=kind;
    w_fail("trap",addr);
}
#else
void xb_import(XbCpu *c, u32 slot, u32 site)
{
    xb_calli(c, rd32(slot), site);
}

void xb_trap(XbCpu *c, u32 addr, u32 kind)
{
    (void)addr, (void)kind;
    xb_x87_stop(c, "a trap instruction"); /* the runner's fault: this vector is no test */
}
#endif
