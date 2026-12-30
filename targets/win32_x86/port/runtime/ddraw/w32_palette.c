#include "w32_packs.h"

u32 w_palette(WObject *o,u32 slot,const u32 *a)
{
    if (a[2]>=256 || !a[3] || a[3]>256-a[2] || !a[4]) return 0x80070057u;
    u32 size=a[3]*4;
    u8 *entries=w_ptr(o->data+a[2]*4,size,slot==6);
    if (slot==4) memmove(w_ptr(a[4],size,1),entries,size);
    else {
        memmove(entries,w_ptr(a[4],size,0),size);
        for (u32 i=0;i<w_object_count;++i) {
            WObject *s=w_objects+i;
            if (s->refs && s->type==W_SURFACE && s->ddraw.palette==o->va && !s->locked) w_draw(s);
        }
    }
    return 0;
}
