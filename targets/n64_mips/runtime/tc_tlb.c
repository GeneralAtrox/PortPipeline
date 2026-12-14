#include "tc_rt.h"

static u32 probe(const Cpu *c, u64 tag) {
    u32 i;
    for (i=0; i<32; ++i) {
        const TlbEntry *e = &c->tlb[i];
        u64 diff = e->tag ^ tag;
        if (!e->present || (diff & 0xc00000ffffffe000ull & ~e->mask)) continue;
        if (!(diff & 255) || (e->lo[0] & e->lo[1] & 1)) return i;
    }
    return 0x80000000u;
}

void tc_tlb(Cpu *c, u32 op) {
    TlbEntry *e = &c->tlb[c->cp[op==6 ? 1 : 0] & 31];
    if (op==8) c->cp[0] = probe(c,c->cp[10]);
    else if (op==1) {
        c->cp[2] = e->lo[0];
        c->cp[3] = e->lo[1];
        c->cp[5] = e->mask;
        c->cp[10] = e->tag;
    } else {
        e->present = 1;
        e->lo[0] = c->cp[2];
        e->lo[1] = c->cp[3];
        e->mask = c->cp[5];
        e->tag = c->cp[10];
    }
}

u32 tc_translate(Cpu *c, u32 addr, int store) {
    u32 i, size;
    u64 leaf;
    const TlbEntry *e;
    if (addr>=0x80000000u && addr<0xc0000000u) return addr & 0x1fffffffu;
    i = probe(c,(sx(addr) & ~0x1fffull) | (c->cp[10] & 255));
    if (i>=32) { c->fault = store ? 3u : 2u; return 0; }
    e = &c->tlb[i];
    size = ((u32)e->mask + 0x2000u)/2;
    leaf = e->lo[(addr & size)!=0];
    if (!(leaf&2)) c->fault = store ? 3u : 2u;
    else if (store && !(leaf&4)) c->fault = 1;
    return ((u32)(leaf<<6) & 0xfffff000u & ~(size-1)) | (addr & (size-1));
}
