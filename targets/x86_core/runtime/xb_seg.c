/* Flat user-mode GDT. Never read a host selector. */
#include "xb_rt.h"

u32 xb_selector(XbCpu *c, u32 index)
{
    if (!c->seg_ready) {
        c->seg[0] = c->seg[2] = c->seg[3] = 0x23;
        c->seg[1] = 0x1b;
        c->seg[4] = 0x3b;
        c->seg[5] = 0;
        c->seg_null = 1u << 5;
        c->seg_ready = 1;
    }
    return c->seg[index];
}

u32 xb_readable(u32 value)
{
    /* GDT only, DPL 3 readable code, data and thread data. */
    u32 id = value & 0xfffcu;
    return id == 0x18u || id == 0x20u || id == 0x38u;
}

void xb_segment_fault(XbCpu *c)
{
    /* Shared non-returning processor-state fault in both judge and port. */
    xb_x87_stop(c, "invalid guest segment");
}

void xb_set_selector(XbCpu *c, u32 index, u32 value)
{
    u32 id = value & 0xfffcu;
    if (index >= 6u || index == 1u || (index == 2u && value != 0x23u)
        || (id && !xb_readable(value))) {
        xb_segment_fault(c);
        return;
    }
    (void)xb_selector(c, index);
    c->seg[index] = (u16)value;
    /* Refuse accesses through null selectors and non-flat bindings that
       do not match the guest memory model. Loading a null selector is legal. */
    c->seg_null = (u16)((c->seg_null & ~(1u << index)) |
        ((!id || ((id == 0x38u) != (index == 4u))) ? 1u << index : 0u));
}
