#include "w32_loader.h"
#include "w32_fast.h"
#ifdef W32_VERIFY_LEAVES
int w_verify_leaves;
#endif

void xb_x87_stop(XbCpu *c,const char *why) { (void)c; w_fail(why,w_thread->target); }
void xb_divide_fault(XbCpu *c,u32 addr) { (void)c; w_fail("divide",addr); }
void w_ret(u32 esp) { w_thread->ret=rd32(esp); }

/* The generated table is immutable across DLL generations. Cache its
 * index only, after validating the live module and access permissions. */
static const XbEntry *lookup(u32 target,u32 *index)
{
    typedef struct { const XbEntry *entry; u32 index; } Slot;
    static Slot cache[8192];
    Slot *slot=cache+((target*2654435761u)>>19);
    if (slot->entry && slot->entry->addr==target) {
        *index=slot->index;
        return slot->entry;
    }
    u32 lo=0,hi=w_entries_count;
    while (lo<hi) {
        u32 mid=lo+(hi-lo)/2;
        if (w_entries(mid)->addr<target) lo=mid+1;
        else hi=mid;
    }
    const XbEntry *entry=w_entries(lo);
    if (!entry || entry->addr!=target) return NULL;
    slot->entry=entry;
    *index=slot->index=lo;
    return entry;
}

/* Dispatch one transfer. A tail JMP may enter shared epilogue code with
 * saved registers or locals still above the caller's return address. */
void w_invoke(XbCpu *c, u32 target, u32 site)
{
    static u8 *seen;
    WThread *t=w_thread;
    u32 previous=t->target, caller=t->site, token=t->token;
    t->fault_pc=0;
    t->target=target; t->site=site; t->token=target;
    t->ret=0;
    if ((target>>28)==8) w_import(c,target&0xfffffff,0);
    else if ((target>>28)==9) w_import(c,target&0xfffffff,1);
    else if ((target>>28)==10) w_method(c,target);
    else {
        u32 id=w_owner(target);
        if (id>=32 || !w_instance(target)) w_fail("invalid code target",target);
        ++t->depth[id];
        u32 lo=0;
        const XbEntry *entry=lookup(target,&lo);
        if (!w_code_page(target) && (!entry || !w_checked_setter(target))) w_fail("invalid code target",target);
        if (w_trace_calls && entry) {
            if (!seen) seen=calloc(w_entries_count,1);
            if (!seen) w_fail("trace allocation",target);
            if (!seen[lo] || (w_module_count>1 && w_owner(site)!=id))
                fprintf(stderr,"call %08x from %08x esp=%08x gen=%u ms=%u\n",
                        target,site,c->esp,w_instance(target),w_ms);
            seen[lo]=1;
        }
        if (!entry) {
            static u32 logged[256];
            u32 *slot=logged+(target*2654435761u>>24);
            if (w_trace && *slot!=target) fprintf(stderr,"fallback %08x from %08x\n",target,site);
            *slot=target;
            w_execute(c,target);
        }
        else entry->fn(c);
        --t->depth[id];
    }
    t->fault_pc=0;
    t->target=previous; t->site=caller; t->token=token;
}

static void call(XbCpu *c,u32 target,u32 site)
{
    u32 expected=rd32(c->esp);
    w_invoke(c,target,site);
    if (w_thread->ret!=expected) w_continue(c,expected);
}

void xb_call(XbCpu *c,u32 target) { call(c,target,w_thread->target); }
void xb_calli(XbCpu *c,u32 target,u32 site) {
    w_msvc_transfer(c,target);
    call(c,target,site);
}

u64 w_icall_slow(XbCpu *c,u32 target,u32 site,u32 expected,WFastIC *ic)
{
    ic->fn=NULL;
    if (!w_trace_calls && w_code_page(target) && w_instance(target) && !w_live(target)) {
        u32 index,id=w_owner(target);
        if (id<32 && lookup(target,&index)) {
            WFastFn fn=w_fast_entry(index);
            if (fn) *ic=(WFastIC){fn,target,w_code_gen,id,w_ic_epoch};
        }
    }
    w_invoke(c,target,site);
    if (w_thread->ret!=expected) w_continue(c,expected);
    return w_result(c);
}
