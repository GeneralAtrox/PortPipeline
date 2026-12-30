/* Recorded device state. A block is guest memory behind a COM-table slot, so
 * a rewind restores it with everything else. The mask marks each recorded
 * word: 1 is a plain value, 2 a texture that the block keeps alive. */
#include "dx7.h"

typedef struct {
    DXContext value;
    u8 mask[sizeof(DXContext)/4];
} Block;

static Block *block(u32 va)
{
    return (Block *)w_ptr(w_object(va,DX_BLOCK)->data,sizeof(Block),1);
}

static void *live(const void *field,size_t size,u8 kind)
{
    size_t offset=(size_t)((const u8 *)field-(const u8 *)&dx);
    if (!dx.recording) return (u8 *)&dx+offset;
    Block *b=block(dx.recording);
    memset(b->mask+offset/4,kind,size/4);
    return (u8 *)&b->value+offset;
}

/* Host state only. A frame restore or another frontend invalidates the
 * device bindings separately. Classify recorded words on apply, never
 * while recording (even an identical value must be in the mask). */
u32 dx_dirty=FF_ALL;

static u32 changes(const void *field)
{
    size_t offset=(size_t)((const u8 *)field-(const u8 *)&dx);
    if (offset<offsetof(FFState,rs)) return FF_CONSTANTS;
    if (offset<offsetof(FFState,stage)) {
        switch ((offset-offsetof(FFState,rs))/4) {
        case 22: case 47: case 136: return FF_RASTER;
        case 7: case 14: case 23: case 57: return FF_DEPTH;
        case 19: case 20: case 27: return FF_BLEND;
        case 15: case 24: case 25: case 28: case 34: case 35: case 36: case 37:
        case 38: case 48: case 60: case 137: case 139: case 140: case 141: return FF_CONSTANTS;
        default: return 0;
        }
    }
    if (offset<offsetof(FFState,vp)) {
        u32 word=(u32)(offset-offsetof(FFState,stage))/4;
        if (word>=66) return 0;
        u32 k=word%33;
        if ((k>=1 && k<=6) || k==11) return FF_CONSTANTS;
        if ((k>=12 && k<=14) || (k>=16 && k<=19)) return FF_SAMPLER0<<(word/33);
        return 0;
    }
    return offset<sizeof(FFState) ? FF_VIEWPORT|FF_CONSTANTS : 0;
}

void dx_store(void *field,const void *value,u32 size)
{
    if (dx.recording) { memcpy(live(field,size,1),value,size); return; }
    if (!memcmp(field,value,size)) return;
    memcpy(field,value,size);
    dx_dirty|=changes(field);
}

void dx_texture(u32 k,u32 va)
{
    dx_ref(live(dx.texture+k,4,2),DX_SURFACE,va);
}

enum { APPLY, CAPTURE, DROP };

static void walk(Block *b,int mode)
{
    for (u32 i=0;i<sizeof b->mask;++i) {
        /* Most recorded blocks cover only a few of the device words. */
        if (!b->mask[i]) {
            if (i+8<=sizeof b->mask) {
                u64 group;
                memcpy(&group,b->mask+i,sizeof group);
                if (!group) i+=7;
            }
            continue;
        }
        u32 *now=(u32 *)&dx+i,*held=(u32 *)&b->value+i;
        if (b->mask[i]==2)
            dx_ref(mode==APPLY ? now : held,DX_SURFACE,mode==APPLY ? *held : mode==CAPTURE ? *now : 0);
        else if (mode==APPLY) dx_store(now,held,4);
        else if (mode==CAPTURE) *held=*now;
    }
}

void dx_drop_block(WObject *o)
{
    walk((Block *)w_ptr(o->data,sizeof(Block),1),DROP);
    dx_free(o->data);
}

void dx_drop_blocks(void)
{
    for (u32 i=0;i<w_object_count;++i)
        if (w_objects[i].refs && w_objects[i].type==DX_BLOCK) w_release(w_objects+i);
    dx.recording=0;
}

u32 dx_blocks(u32 slot,u32 a)
{
    if (slot==22) {
        if (dx.recording) return DX_IN_BLOCK;
        u32 data=dx_alloc(sizeof(Block));
        if (!data) return DX_OOM;
        WObject *o=w_create(DX_BLOCK,0);
        o->data=data; dx.recording=o->va;
        return 0;
    }
    if (slot==23) {
        if (!dx.recording) return DX_NOT_IN_BLOCK;
        if (!w_span(a,4,1)) return DX_INVALID;
        wr32(a,dx.recording); dx.recording=0;
        return 0;
    }
    WObject *o=w_lookup_object(a);
    if (dx.recording) return DX_IN_BLOCK;
    if (!o || o->type!=DX_BLOCK) return DX_INVALID;
    if (slot==41) w_release(o);
    else walk(block(a),slot==39 ? APPLY : CAPTURE);
    return 0;
}
