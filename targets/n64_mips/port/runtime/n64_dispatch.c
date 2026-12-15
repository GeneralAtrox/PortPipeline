#include "n64.h"
#include "qa_trace.h"
#ifdef PORT_LUA_MODS
extern u64 n64_lua_mask;
int n64_lua_enter(Cpu *, u32);
void n64_lua_leave(Cpu *);
#endif
Block blocks[16384];
static FILE *trace;
static u32 misses;
static u32 words[MAX_RAM/4];
static u32 seen[MAX_RAM/4];
u64 fallback,translated;
void profile(const char *path) {
    if (trace) fclose(trace);
    trace=path?fopen(path,"wb"):NULL;
    memset(seen,0,sizeof(seen));
}
void record_word(u32 pc,u32 w) {
    u32 i=(pc&(MAX_RAM-1))/4;
    if (seen[i]==(pc|1u) && words[i]==w) return;
    seen[i]=pc|1u; /* aligned virtual PC, including TLB aliases */
    words[i]=w;
    if (!trace && misses++<12) fprintf(stderr,"Untranslated PC %08x, word %08x\n",pc,w);
    if (trace) {
        fwrite(&pc,4,1,trace);
        fwrite(&w,4,1,trace);
    }
}
/* A taken load/status-mask/branch loop with an empty slot has no visible
 * effects between device events. Never skip reads of counters or semaphores. */
static int polling(Cpu *c,u32 pc) {
    if (c->pc!=pc-8 && c->pc!=pc-4) return 0;
    const u8 *p=span(c->pc,16);
    if (!p) return 0;
    u32 load=be32(p),reg=load>>16&31,base=load>>21&31;
    /* LUI r,hi / LBU r,lo(r) / BEQ r,zero,loop. With synchronous
     * DMA, only a guest interrupt can change this RDRAM flag. */
    if (c->pc==pc-8 && load>>26==15 && reg && !base &&
        be32(p+4)>>16==(0x9000|(reg<<5)|reg) &&
        be32(p+8)>>16==(0x1000|(reg<<5))) {
        u32 flag=(load<<16)+(u32)(s32)(s16)be32(p+4);
        return flag>=0x80000000 && flag<0xc0000000 && span(flag,1)!=NULL;
    }
    if ((load>>26)!=35 || reg==base || !reg) return 0;
    u32 addr=(u32)(c->r[base]+(u64)(s64)(s16)load)&0x1fffffff;
    if (addr!=0x0450000c && addr!=0x04300008 && addr!=0x04040010) return 0;
    if (c->pc==pc-8 && (be32(p+4)>>16)!=(0x3000|(reg<<5)|reg)) return 0;
    u32 branch=be32(p+(pc-c->pc));
    return (branch>>26==4 || branch>>26==5) && (branch>>21&31)==reg && !(branch&0x1f0000);
}
int run_to(u32 vi) {
    Cpu *c=&m.cpu;
    while (m.vi<vi) {
        irq_poll(c);
        u32 pc=c->pc;
        int mapped=pc<0x80000000 || pc>=0xc0000000;
        u32 phys=mapped?tc_translate(c,pc,0):pc;
        const u8 *code=span(phys,8);
        if (c->fault || !code || (pc&3)) {
            fprintf(stderr,"invalid PC %08x RA %08x\n",pc,(u32)c->r[31]);
            return 0;
        }
        Block fn=blocks[(pc>>9)&16383];
        /* A branch at the end of a TLB page may have a non-contiguous
         * delay slot. Build the guard from both live instruction words. */
        u8 pair[8];
        if (mapped && (pc&4095)==4092) {
            u32 next=tc_translate(c,pc+4,0);
            const u8 *slot=span(next,4);
            if (c->fault || !slot) { c->fault=0; fn=NULL; }
            else { memcpy(pair,code,4); memcpy(pair+4,slot,4); code=pair; }
        }
        if (qa_watching) qa_guest_pc=pc;
#ifdef PORT_LUA_MODS
        int hooked=(n64_lua_mask & (1ull << ((pc>>2)&63))) && n64_lua_enter(c,pc);
#endif
        u32 n=fn?fn(c,code):0;
        if (!n) n=interpret(c);
        else {
            translated+=n;
            if (c->fault) {
                c->pc=pc;
                exception(c,c->fault,0);
            }
        }
#ifdef PORT_LUA_MODS
        if (hooked) n64_lua_leave(c);
#endif
        if (!mapped && n==2 && c->pc<=pc && be32(code+4)==0 &&
            (c->pc==pc || polling(c,pc))) advance(0);
        else advance(n);
    }
    return 1;
}
