/* Handler3 transfer ABI. All addresses and frame words are guest values.
   The host dispatcher owns fault delivery and the saved fault context. It
   supplies a separate working CPU, an actual guest return slot for a filter
   or cleanup, and the live registration node selected from that thread's FS
   chain. No host stack or host pointer is written into the guest. */
#ifndef XB_SEH_H
#define XB_SEH_H
#include "xb_rt.h"

typedef struct XbSehScope {
    u32 outer, filter, handler;
} XbSehScope;

typedef struct XbSehOwner {
    u32 owner, walker, table, count;
    const XbSehScope *scopes;
    void (*enter)(XbCpu *, u32);
    u32 cookie, header[4];
} XbSehOwner;

enum {
    XB_SEH_RESUME = -1, XB_SEH_SEARCH = 0, XB_SEH_ACCEPT = 1,
    XB_SEH_INVALID = 2, XB_SEH_LANDED = 3, XB_SEH_CLEANED = 4
};

/* A stale, detached or edited record is fatal to dispatch. rd32/wr32
   enforce guest mapping permissions. Bound the chain even for cycles. */
static inline const XbSehScope *xb_seh_scope(XbCpu *c, const XbSehOwner *owner, u32 node, u32 level)
{
    u32 p = rd32(c->fs_base), n, slot;
    const XbSehScope *s;
    if (level >= owner->count || node < 8u || node > 0xffffffefu || (node & 3u)) return 0;
    for (n = 0; p != node && n < 1024u; ++n) {
        if (!p || (p & 3u) || p > 0xfffffff0u) return 0;
        p = rd32(p);
    }
    if (p != node || rd32(node + 4u) != owner->walker) return 0;
    if (owner->cookie) {
        u32 key = rd32(owner->cookie), bp = node + 16u;
        if ((rd32(node+8u) ^ key) != owner->table) return 0;
        for (n = 0; n < 4u; ++n)
            if (rd32(owner->table+4u*n) != owner->header[n]) return 0;
        for (n = 0; n < 4u; n += 2u) {
            if (!n && owner->header[n] == 0xfffffffeu) continue;
            if ((rd32(bp+owner->header[n]) ^ (bp+owner->header[n+1u])) != key) return 0;
        }
    } else if (rd32(node+8u) != owner->table) return 0;
    s = owner->scopes + level;
    slot = owner->table + (owner->cookie ? 16u : 0u) + 12u * level;
    if (rd32(slot) != s->outer || rd32(slot + 4u) != s->filter || rd32(slot + 8u) != s->handler) return 0;
    return s;
}

/* Search does not unwind. Outer filters can be queried while an inner
   scope is still active. A negative result resumes the saved fault context,
   zero continues searching and positive requests unwind before landing. */
static inline int xb_seh_filter(XbCpu *c, const XbSehOwner *owner, u32 node, u32 level, u32 pointers)
{
    const XbSehScope *s = xb_seh_scope(c, owner, node, level);
    u32 current, sp = c->esp;
    if (!s || !s->filter || !pointers) return XB_SEH_INVALID;
    current = rd32(node + 12u);
    while (current != level) {
        const XbSehScope *inner = xb_seh_scope(c, owner, node, current);
        if (!inner || inner->outer >= current) return XB_SEH_INVALID;
        current = inner->outer;
    }
    c->ebp = node + 16u;
    wr32(node - 4u, pointers);
    owner->enter(c, s->filter);
    if (c->esp != sp + 4u) return XB_SEH_INVALID;
    return (c->eax & 0x80000000u) ? XB_SEH_RESUME : c->eax ? XB_SEH_ACCEPT : XB_SEH_SEARCH;
}

/* Unwind one active level. A null filter runs its cleanup. For an accepted
   handler, the guest MOV ESP,[EBP-18h] discards the filter stack and control
   follows the owner's own join and epilogue. The dispatcher must retire the
   suspended owner invocation after XB_SEH_LANDED. */
static inline int xb_seh_transfer(XbCpu *c, const XbSehOwner *owner, u32 node, u32 level, int accepted)
{
    const XbSehScope *s = xb_seh_scope(c, owner, node, level);
    u32 sp = c->esp;
    if (!s || rd32(c->fs_base) != node || rd32(node + 12u) != level || (accepted && !s->filter))
        return XB_SEH_INVALID;
    wr32(node + 12u, s->outer);
    if (s->filter && !accepted) return XB_SEH_SEARCH;
    c->ebp = node + 16u;
    owner->enter(c, s->handler);
    if (accepted) return XB_SEH_LANDED;
    if (c->esp != sp + 4u || c->ebp != node + 16u || rd32(c->fs_base) != node ||
        rd32(node + 12u) != s->outer) return XB_SEH_INVALID;
    return XB_SEH_CLEANED;
}
#endif
