/* MSVC x86 EH3. The port supplies the thread's live registration node,
   saved exception object and a separate working CPU with a guest call slot.
   Match and bind use guest RTTI, PMDs, qualifiers, copy constructors and
   reference semantics. An unsupported match or failed bind must be fatal.
   A throw/rethrow transfers nonlocally to the dispatcher, never returning
   through a suspended catch or destructor. No host address enters the guest. */
#ifndef XB_CXX_EH_H
#define XB_CXX_EH_H
#include "xb_rt.h"

typedef struct XbCxxAction { u32 to, entry; } XbCxxAction;
typedef struct XbCxxTry { u32 low, high, last, first, count, table; } XbCxxTry;
typedef struct XbCxxCatch { u32 flags, type, offset, entry; } XbCxxCatch;
typedef struct XbCxxJoin { u32 entry, resume; } XbCxxJoin;
typedef struct XbCxxOwner {
    u32 owner, stub, info, unwind, tries;
    u32 states;
    const XbCxxAction *actions;
    u32 regions;
    const XbCxxTry *blocks;
    u32 handlers;
    const XbCxxCatch *catches;
    u32 joins;
    const XbCxxJoin *continuations;
    void (*enter)(XbCpu *, u32);
    u32 magic, es, eh_flags, cookie, eh_disp, gs_disp;
} XbCxxOwner;

enum { XB_CXX_TERMINATE = -2, XB_CXX_INVALID = -1, XB_CXX_SEARCH = 0, XB_CXX_MATCH = 1, XB_CXX_LANDED = 2 };
typedef struct XbCxxSelection { u32 state, region, handler; } XbCxxSelection;
typedef int (*XbCxxMatch)(void *exception, const XbCxxCatch *handler);
typedef int (*XbCxxBind)(void *exception, const XbCxxCatch *handler, XbCpu *work, u32 frame);

static inline int xb_cxx_eh_valid(XbCpu *c, const XbCxxOwner *o, u32 node)
{
    u32 i, p = rd32(c->fs_base);
    if (node < 8u || node > 0xfffffff0u || (node & 3u)) return 0;
    for (i = 0; p != node && i < 1024u; ++i) {
        if (!p || p > 0xfffffff0u || (p & 3u)) return 0;
        p = rd32(p);
    }
    if (p != node || rd32(p+4u) != o->stub || rd32(o->info) != o->magic ||
        (o->magic >= 0x19930521u && rd32(o->info+28u) != o->es) ||
        (o->magic == 0x19930522u && rd32(o->info+32u) != o->eh_flags) ||
        rd32(o->info+4u) != o->states || rd32(o->info+8u) != o->unwind ||
        rd32(o->info+12u) != o->regions || rd32(o->info+16u) != o->tries ||
        rd32(o->info+20u) != 0u) return 0;
    if (o->cookie) {
        u32 encoded = rd32(o->cookie) ^ (node+12u);
        if (rd32(node+o->eh_disp) != encoded ||
            (o->gs_disp && rd32(node+o->gs_disp) != encoded)) return 0;
    }
    for (i = 0; i < o->states; ++i) {
        p = o->unwind + 8u*i;
        if (rd32(p) != o->actions[i].to || rd32(p+4u) != o->actions[i].entry) return 0;
    }
    for (i = 0; i < o->regions; ++i) {
        const XbCxxTry *t = o->blocks+i;
        u32 j;
        p = o->tries + 20u*i;
        if (rd32(p) != t->low || rd32(p+4u) != t->high || rd32(p+8u) != t->last ||
            rd32(p+12u) != t->count || rd32(p+16u) != t->table) return 0;
        for (j = 0; j < t->count; ++j) {
            const XbCxxCatch *h = o->catches+t->first+j;
            p = t->table + 16u*j;
            if (rd32(p) != h->flags || rd32(p+4u) != h->type ||
                rd32(p+8u) != h->offset || rd32(p+12u) != h->entry) return 0;
        }
    }
    return 1;
}

/* Compiler order is inner to outer, then source order within the try.
   On rethrow the dispatcher supplies the original exception and the current
   catch state, outside the protected interval that selected this handler. */
static inline int xb_cxx_eh_search(XbCpu *c, const XbCxxOwner *o, u32 node,
                                    void *exception, XbCxxMatch match, XbCxxSelection *out)
{
    u32 state, i, j;
    if (!out || !exception || !xb_cxx_eh_valid(c, o, node)) return XB_CXX_INVALID;
    state = rd32(node+8u);
    if (state == 0xffffffffu) return (o->eh_flags & 4u) ? XB_CXX_TERMINATE : XB_CXX_SEARCH;
    if (state >= o->states) return XB_CXX_INVALID;
    for (i = 0; i < o->regions; ++i) {
        const XbCxxTry *t = o->blocks+i;
        if (state < t->low || state > t->high) continue;
        for (j = 0; j < t->count; ++j) {
            const XbCxxCatch *h = o->catches+t->first+j;
            int result = !h->type ? XB_CXX_MATCH : match ? match(exception, h) : XB_CXX_INVALID;
            if (result == XB_CXX_SEARCH) continue;
            if (result != XB_CXX_MATCH) return XB_CXX_INVALID;
            out->state = state;
            out->region = i;
            out->handler = t->first+j;
            return XB_CXX_MATCH;
        }
    }
    return (o->eh_flags & 4u) ? XB_CXX_TERMINATE : XB_CXX_SEARCH;
}

/* Check the entire route before destruction. Advance the live state before
   entering each funclet so a nested fault cannot repeat a destructor. */
static inline int xb_cxx_eh_unwind(XbCpu *c, const XbCxxOwner *o, u32 node, u32 target)
{
    u32 state, next, sp = c->esp;
    if (!xb_cxx_eh_valid(c, o, node) || rd32(c->fs_base) != node ||
        (target != 0xffffffffu && target >= o->states)) return XB_CXX_INVALID;
    state = rd32(node+8u);
    for (next = state; next != target; next = o->actions[next].to) {
        if (next >= o->states || (o->actions[next].to != 0xffffffffu && o->actions[next].to >= next))
            return XB_CXX_INVALID;
    }
    while (state != target) {
        const XbCxxAction *a = o->actions+state;
        state = a->to;
        wr32(node+8u, state);
        if (a->entry) {
            u32 ret = rd32(sp);
            c->ebp = node+12u;
            o->enter(c, a->entry);
            if (c->esp != sp+4u || rd32(sp) != ret || c->ebp != node+12u ||
                rd32(c->fs_base) != node || rd32(node+8u) != state) return XB_CXX_INVALID;
            c->esp = sp;
        }
    }
    return XB_CXX_MATCH;
}

/* Global unwind has reached this frame. The host binds the catch object
   while the original is still alive. A landing retires the suspended owner. */
static inline int xb_cxx_eh_transfer(XbCpu *c, const XbCxxOwner *o, u32 node, void *exception,
                                     XbCxxMatch match, XbCxxBind bind, const XbCxxSelection *pick)
{
    XbCxxSelection current;
    const XbCxxTry *t;
    const XbCxxCatch *h;
    u32 i, sp = c->esp, saved, ret;
    if (!pick || rd32(c->fs_base) != node ||
        xb_cxx_eh_search(c, o, node, exception, match, &current) != XB_CXX_MATCH ||
        pick->state != current.state || pick->region != current.region ||
        pick->handler != current.handler) return XB_CXX_INVALID;
    t = o->blocks+current.region;
    h = o->catches+current.handler;
    saved = rd32(node-4u);
    ret = rd32(sp);
    if (!saved || saved > node || (saved & 3u)) return XB_CXX_INVALID;
    if (h->offset && (!bind || bind(exception, h, c, node+12u) != XB_CXX_MATCH ||
                      c->esp != sp || rd32(node+8u) != current.state)) return XB_CXX_INVALID;
    if (xb_cxx_eh_unwind(c, o, node, t->low) != XB_CXX_MATCH) return XB_CXX_INVALID;
    wr32(node+8u, t->high+1u);
    c->ebp = node+12u;
    o->enter(c, h->entry);
    if (c->esp != sp+4u || rd32(sp) != ret || c->ebp != node+12u ||
        rd32(c->fs_base) != node) return XB_CXX_INVALID;
    for (i = 0; i < o->joins; ++i) {
        const XbCxxJoin *j = o->continuations+i;
        if (j->entry == h->entry && j->resume == c->eax) {
            wr32(node-4u, saved);
            c->esp = saved;
            o->enter(c, j->resume);
            return XB_CXX_LANDED;
        }
    }
    return XB_CXX_INVALID;
}
#endif
