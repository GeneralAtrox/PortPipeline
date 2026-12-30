/* Fable copies its ARGB surface into the device cursor. The bitmap
 * outlives the source COM object and is never part of render-target data. */
#include "native_game.h"

static struct {
    u32 w,h,x,y,visible;
    u32 pixels[256*256];
} cursor9;
static int cursor_changed;

void n_cursor_state(Snapshot *s)
{
    SAVE(cursor9.w); SAVE(cursor9.h); SAVE(cursor9.x); SAVE(cursor9.y); SAVE(cursor9.visible);
    if (cursor9.w) w_bytes(s,cursor9.pixels,(size_t)cursor9.w*cursor9.h*4);
    if (s->load) cursor_changed=1;
}

void n_cursor_apply(void)
{
    if (!cursor_changed || w_headless || w_replaying) return;
    if (cursor9.w)
        pg_native_cursor_image(cursor9.pixels,(int)cursor9.w,(int)cursor9.h,
                               (int)cursor9.x,(int)cursor9.y,640.f/nine.params[0]);
    pg_native_cursor(cursor9.visible ? PG_CURSOR_IMAGE : PG_CURSOR_SYSTEM);
    pg_native_mouse_mode(cursor9.visible ? PG_MOUSE_POINTER : PG_MOUSE_LOOK);
    cursor_changed=0;
}

void n_cursor_reset(void)
{
    if (!cursor9.w) return;
    cursor9.w=cursor9.visible=0;
    cursor_changed=1;
    n_cursor_apply();
}

static u32 cursor_method(u32 slot,u32 x,u32 y,u32 z)
{
    if (slot==11) { w_cursor(x,y); return 0; }
    if (slot==12) {
        u32 before=cursor9.visible;
        if (cursor9.w && before!=(u32)!!x) {
            cursor9.visible=!!x;
            cursor_changed=1;
            n_cursor_apply();
        }
        return before;
    }
    if (!z) return BAD;
    WObject *o=w_object(z,N_SURF);
    Image9 m=o->d3d9;
    if (m.format!=21 || m.w>256 || m.h>256 || (m.w&(m.w-1)) || (m.h&(m.h-1)) ||
        x>=m.w || y>=m.h || o->locked || (m.parent && n_obj(m.parent)->locked) || !n_sync(o,0)) return BAD;
    cursor9.w=m.w; cursor9.h=m.h; cursor9.x=x; cursor9.y=y;
    memcpy(cursor9.pixels,w_ptr(o->data,n_slice(m),0),n_slice(m));
    cursor_changed=1;
    n_cursor_apply();
    return 0;
}
