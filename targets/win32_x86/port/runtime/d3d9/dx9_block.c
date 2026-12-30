/* State blocks hold their own COM references. The per-word mask also
 * records explicit writes of the current value and partial constant ranges. */
#include "dx9.h"

typedef struct {
    Device9 value;
    u8 mask[sizeof(Device9)/4];
} Block;

static Block *block(WObject *o) { return (Block *)w_ptr(o->data,sizeof(Block),1); }

static void *select_field(Block *b,void *field,size_t size,int ref)
{
    size_t offset=(u8 *)field-(u8 *)&nine;
    memset(b->mask+offset/4,ref ? 2 : 1,size/4);
    return (u8 *)&b->value+offset;
}

void n_store(void *field,const void *value,u32 size)
{
    if (nine.recording && field!=nine.gamma)
        field=select_field(block(n_obj(nine.recording)),field,size,0);
    memcpy(field,value,size);
}

void n_bind(u32 *field,u32 va)
{
    if (nine.recording) field=select_field(block(n_obj(nine.recording)),field,4,1);
    n_set(field,va);
}

static void exchange(Block *b,int apply,int drop)
{
    for (u32 i=0;i<sizeof b->mask;++i) if (b->mask[i]) {
        void *live=(u8 *)&nine+4*i,*held=(u8 *)&b->value+4*i;
        if (b->mask[i]==2) {
            if (drop) n_set(held,0);
            else if (apply) n_set(live,*(u32 *)held);
            else n_set(held,*(u32 *)live);
        } else if (!drop) memcpy(apply ? live : held,apply ? held : live,4);
    }
}

void n_drop_block(WObject *o)
{
    exchange(block(o),0,1);
    w_heap(A_GlobalFree,&o->data);
}

u32 n_block_method(WObject *o,u32 slot,const u32 *a)
{
    if (!slot) return n_query(o,a);
    if (slot==3) return n_get(nine.device,a[1]);
    if (nine.recording) return BAD;
    exchange(block(o),slot==5,0);
    return 0;
}

static int vertex_state(u32 k)
{
    return k==22 || k==28 || k==29 || k==48 || (k>=128 && k<=167) ||
        (k>=170 && k<=173) || k==178 || k==179 || (k>=181 && k<=184);
}

static void preset(Block *b,u32 kind)
{
#define MARK(field,ref) select_field(b,&nine.field,sizeof nine.field,ref)
    if (kind!=3) {
        MARK(ps,1); MARK(regs[1],0); MARK(sampler,0); MARK(ff.stage,0); MARK(scissor,0);
    }
    if (kind!=2) {
        MARK(vs,1); MARK(regs[0],0); MARK(decl,1); MARK(fvf,0);
        MARK(ff.lights,0); MARK(ff.enabled,0); MARK(ff.material,0);
    }
    for (u32 k=0;k<256;++k)
        if (kind==1 || vertex_state(k)==(kind==3)) MARK(ff.rs[k],0);
    if (kind==1) {
        MARK(transform,0); MARK(world,0); MARK(ff.matrix,0); MARK(planes,0); MARK(ff.vp,0); MARK(ff.min_z,0); MARK(ff.max_z,0);
        MARK(ib,1); MARK(tex,1);
        for (u32 i=0;i<16;++i) {
            MARK(streams[i],0); MARK(streams[i].vb,1);
        }
    }
#undef MARK
    exchange(b,0,0);
}

u32 n_blocks(u32 slot,u32 kind,u32 out)
{
    if (slot==61) {
        if (!nine.recording || !w_span(kind,4,1)) return BAD;
        wr32(kind,nine.recording); nine.recording=0;
        return 0;
    }
    if (nine.recording || (slot==59 && (!kind || kind>3 || !w_span(out,4,1)))) return BAD;
    u32 addr=slot==59 ? out : w_alloc(4);
    u32 hr=n_allocate(N_BLOCK,sizeof(Block),addr);
    if (hr) return hr;
    if (slot==60) nine.recording=rd32(addr);
    else preset(block(n_obj(rd32(addr))),kind);
    return 0;
}
