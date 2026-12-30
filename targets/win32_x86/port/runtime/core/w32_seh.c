#include "w32_loader.h"

static int same(u32 va,const char *form,u32 n)
{
    const u8 *p=w_span(va,n,0);
    if (!p) return 0;
    for (u32 i=0;i<n;++i) if (form[i]!='?' && p[i]!=(u8)form[i]) return 0;
    return 1;
}

/* Older CRTs push the saved exception code straight into _exit. Newer
 * executable startup code also checks the managed-app flag and calls
 * _c_exit. Only recognise that second form at the process entry, with
 * matching load, push, branch target and return register. */
static int exit_handler(u32 owner,const XbSehScope *s)
{
    u32 h=s->handler;
    if (same(h,"\x8b\x65\xe8\xff\x75?\xe8",7))
        return rd8(s->filter+9)==rd8(h+5);
    if (owner!=w_entry || h!=s->filter+20) return 0;
    static const char linked[]="\x8b\x65\xe8\x8b\x7d?\x83\x7d\xe4\x00\x75\x06\x57"
                               "\xe8????\xe8????\x83\x4d\xfc\xff\x8b\xc7";
    static const char imported[]="\x8b\x65\xe8\x8b\x75?\x83\x7d\xe4\x00\x75\x07\x56"
                                 "\xff\x15????\xff\x15????\x83\x4d\xfc\xff\x8b\xc6";
    return (same(h,linked,sizeof linked-1) || same(h,imported,sizeof imported-1)) &&
        rd8(s->filter+9)==rd8(h+5);
}

/* The C runtime wraps the whole program, and each thread it starts, in
 * __try { main(); } __except(_XcptFilter(...)) { _exit(code); }. That frame
 * only ends the process, so the code under it need not stay precise: a fault
 * there stops the run instead. Any other frame can resume the guest. */
int w_seh_precise(const XbSehOwner *o)
{
    static struct { const XbSehOwner *owner; int precise; } known[64];
    u32 k=(o->owner*2654435761u)>>26;
    if (known[k].owner!=o) {
        const XbSehScope *s=o->scopes;
        known[k].precise=o->count!=1 || !s->filter || s->outer!=UINT32_MAX ||
            !same(s->filter,"\x8b\x45\xec\x8b\x08\x8b\x09\x89\x4d?\x50\x51\xe8????\x59\x59\xc3",20) ||
            !exit_handler(o->owner,s);
        known[k].owner=o;
    }
    return known[k].precise;
}

/* Bind the descriptor to this invocation, not just to a code address.
 * In a fixed EBP handler3 frame the registration is at entry ESP - 20.
 * The host scope lives on the guest fiber and never enters guest memory. */
void w_seh_enter(XbCpu *c,const XbSehOwner *owner)
{
    WScope s;
    w_scope_begin(&s);
    s.owner=owner;
    w_thread->seh_depth+=(u32)w_seh_precise(owner);
    s.generation=w_instance(owner->owner);
    s.node=c->esp-20;
    s.previous=rd32(c->fs_base);
    if (!setjmp(s.host)) owner->enter(c,owner->owner);
    else {
        /* All intervening C activations have retired. The landing executes
         * MOV ESP,[EBP-18h] and the original register pops and RET itself. */
        u32 level=rd32(s.node+12);
        w_thread->seh_busy=0;
        if (xb_seh_transfer(c,owner,s.node,level,1)!=XB_SEH_LANDED)
            w_fail("invalid SEH landing",s.node);
    }
    if (rd32(c->fs_base)!=s.previous) w_fail("SEH chain not restored",s.node);
    w_scope_end(&s);
}

static WScope *activation(WScope *s,u32 node,u32 sp)
{
    XbCpu *c=&w_thread->cpu;
    u32 teb=c->fs_base;
    while (s && !s->owner) s=s->parent;
    if (!s || s->node!=node || (node&3) || node<sp || node<rd32(teb+8)+8 ||
        node>rd32(teb+4)-24 || rd32(node)!=s->previous || s->previous<=node ||
        rd32(node+4)!=s->owner->walker || rd32(node+8)!=s->owner->table) {
        fprintf(stderr,"SEH node=%08x handler=%08x scope=%08x fault pc=%08x\n",node,
                w_span(node,8,0) ? rd32(node+4) : 0,s ? s->node : 0,w_thread->fault_pc);
        w_fail("invalid SEH registration",node);
    }
    w_guard(s->owner->owner,s->generation);
    return s;
}

static const XbSehScope *checked(XbCpu *c,WScope *s,u32 level)
{
    const XbSehScope *row=xb_seh_scope(c,s->owner,s->node,level);
    if (!row || (row->outer!=UINT32_MAX && row->outer>=level))
        w_fail("invalid SEH metadata",s->node);
    return row;
}

/* EXCEPTION_RECORD(80), i386 CONTEXT(716) and EXCEPTION_POINTERS(8).
 * Only integer, segment and control groups are marked valid. */
static u32 exception(const XbCpu *c,u32 pc,u32 va,int write)
{
    u32 record=(c->esp-816)&~15u,ctx=record+80,ptr=ctx+716;
    if (record>=c->esp || record<rd32(c->fs_base+8)+4 || c->esp>rd32(c->fs_base+4))
        w_fail("SEH stack bounds",c->esp);
    memset(w_ptr(record,816,1),0,816);
    wr32(record,0xc0000005u); wr32(record+12,pc); wr32(record+16,2);
    wr32(record+20,write ? 1 : 0); wr32(record+24,va);
    wr32(ptr,record); wr32(ptr+4,ctx);
    w_context(c,ctx,pc);
    return ptr;
}

void w_context(const XbCpu *c,u32 ctx,u32 pc)
{
    wr32(ctx,0x10007);
    wr32(ctx+140,c->seg[5]); wr32(ctx+144,c->seg[4]);
    wr32(ctx+148,c->seg[0]); wr32(ctx+152,c->seg[3]);
    wr32(ctx+156,c->edi); wr32(ctx+160,c->esi); wr32(ctx+164,c->ebx);
    wr32(ctx+168,c->edx); wr32(ctx+172,c->ecx); wr32(ctx+176,c->eax);
    wr32(ctx+180,c->ebp); wr32(ctx+184,pc); wr32(ctx+188,c->seg[1]);
    wr32(ctx+192,2u|c->cf|(c->pf<<2)|(c->af<<4)|(c->zf<<6)|(c->sf<<7)|
         ((u32)!w_thread->irq_disabled<<9)|(c->df<<10)|(c->of<<11)|(w_thread->eflags_id<<21));
    wr32(ctx+196,c->esp); wr32(ctx+200,c->seg[2]);
}

static void unwind(XbCpu *c,WScope *selected,u32 accepted,u32 sp)
{
    u32 fault_sp=c->esp;
    wr32(sp+8,2); /* EXCEPTION_UNWINDING in the original guest record */
    WScope *s=w_scope_current();
    for (;;) {
        u32 node=rd32(c->fs_base);
        s=activation(s,node,sp);
        u32 level=rd32(node+12);
        while (level!=UINT32_MAX && !(s==selected && level==accepted)) {
            const XbSehScope *row=checked(c,s,level);
            c->esp=sp;
            wr32(sp,W_END);
            int result=xb_seh_transfer(c,s->owner,node,level,0);
            if (result!=(row->filter ? XB_SEH_SEARCH : XB_SEH_CLEANED) ||
                rd32(node+12)!=row->outer || rd32(c->fs_base)!=node)
                w_fail("SEH cleanup",node);
            level=row->outer;
        }
        if (s==selected) {
            u32 saved=rd32(node-8);
            if (level!=accepted || saved<fault_sp || saved>node-8)
                w_fail("invalid SEH saved stack",saved);
            wr32(sp+8,0);
            w_scope_restore(s);
            longjmp(s->host,1);
        }
        wr32(c->fs_base,s->previous);
        s=s->parent;
    }
}

/* The program-wide handler only ends the process, so say what ended it. The
 * stack is searched for return addresses: words that follow a call. */
static void fatal(const XbCpu *c,u32 pc,u32 va,int write)
{
    fprintf(stderr,"W32 guest access violation ended the program: %s %08x pc=%08x target=%08x "
            "eax=%08x ecx=%08x edx=%08x ebx=%08x esi=%08x edi=%08x\n  calls",
            write ? "write" : "read",va,pc,w_thread->target,c->eax,c->ecx,c->edx,c->ebx,c->esi,c->edi);
    u32 top=rd32(c->fs_base+4);
    for (u32 p=c->esp&~3u,n=0;p<top && p<c->esp+8192 && n<32;p+=4) {
        u32 at=rd32(p);
        if (at<8 || !w_code_page(at) || !w_code_page(at-7) ||
            (rd8(at-5)!=0xe8 && rd8(at-6)!=0xff && rd8(at-2)!=0xff && rd8(at-3)!=0xff)) continue;
        fprintf(stderr," %08x",at); ++n;
    }
    fputc('\n',stderr);
}

void w_access_fault(u32 va,int write)
{
    WThread *t=w_thread;
    if (!t->tid || !w_scope_current()) return;
    XbCpu *c=&t->cpu, saved=*c;
    if (w_trace) fprintf(stderr,"access violation at %08x address=%08x write=%d\n",t->fault_pc,va,write);
    u32 pc=t->fault_pc,ret=t->ret,irq=t->irq_disabled,id=t->eflags_id;
    t->seh_busy=1;
    u32 ptr=exception(c,pc,va,write),sp=rd32(ptr)-4;
    u32 head=rd32(c->fs_base),node=head;
    WScope *s=w_scope_current();
    for (u32 n=0;node!=UINT32_MAX && n<1024;++n) {
        s=activation(s,node,saved.esp);
        u32 current=rd32(node+12);
        for (u32 level=current;level!=UINT32_MAX;) {
            const XbSehScope *row=checked(c,s,level);
            if (row->filter) {
                *c=saved;
                c->esp=sp;
                wr32(sp,W_END);
                int disposition=xb_seh_filter(c,s->owner,node,level,ptr);
                if (disposition==XB_SEH_INVALID || rd32(node+12)!=current ||
                    rd32(c->fs_base)!=head || c->fs_base!=saved.fs_base)
                    w_fail("invalid SEH filter",node);
                *c=saved;
                t->ret=ret; t->irq_disabled=irq; t->eflags_id=id; t->fault_pc=pc;
                if (w_trace) fprintf(stderr,"SEH AV pc=%08x address=%08x owner=%08x level=%u filter=%d\n",
                                     pc,va,s->owner->owner,level,disposition);
                if (disposition==XB_SEH_RESUME) {
                    t->seh_busy=0;
                    return;
                }
                if (disposition==XB_SEH_ACCEPT && !w_seh_precise(s->owner)) fatal(&saved,pc,va,write);
                if (disposition==XB_SEH_ACCEPT) unwind(c,s,level,sp);
            }
            level=row->outer;
        }
        node=s->previous;
        s=s->parent;
    }
    w_fail("unhandled guest access violation",va);
}

/* The compiler calls RtlUnwind with the next instruction as target.
 * Run the registered termination handlers before returning there. */
u32 w_seh(const u32 *a)
{
    XbCpu *c=&w_thread->cpu;
    u32 teb=c->fs_base, node=rd32(teb);
    if (a[1]!=rd32(c->esp)) w_fail("unsupported unwind target",a[1]);
    u32 record=a[2],sp=c->esp;
    c->esp-=800;
    memset(w_ptr(c->esp,800,1),0,800);
    if (!record) { record=c->esp; wr32(record,0xc0000027u); }
    wr32(record+4,rd32(record+4)|2);
    while (node!=a[0] && (node!=UINT32_MAX || a[0])) {
        if (node<rd32(teb+8) || node>rd32(teb+4)-8 || rd32(node)<=node)
            w_fail("invalid SEH chain",node);
        u32 args[]={record,node,c->esp+80,c->esp+796};
        if (w_callback(rd32(node+4),args,4,1)!=1) w_fail("SEH disposition",node);
        node=rd32(node);
        wr32(teb,node);
    }
    c->esp=sp;
    return a[3];
}
