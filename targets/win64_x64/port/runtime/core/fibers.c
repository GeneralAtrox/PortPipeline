/* Switch between translated continuations at an import boundary. Each stack,
   saved register file and FLS vector resides in guest memory. TLS and the TEB
   stay with the scheduling thread. gs:[20h] points at the fiber data pointer. */
#include "w64.h"

typedef struct Fiber {
    u64 data,next,stack,high,low,owner;
    u8 fls[512],regs[offsetof(X64Cpu,context)];
} Fiber;
static Fiber *lookup(Machine *m,u64 handle)
{
    for(u64 h=GET(m->cpu.gs_base+0x1a00,8);h;h=GET(h+8,8))
        if(h==handle) return (Fiber *)M(h,sizeof(Fiber));
    return NULL;
}
static u64 fail(Machine *m,u32 err){PUT(m->d.scratch+48,4,err);return 0;}
u64 w_fibers(Machine *m,const char *name)
{
    X64Cpu *c=&m->cpu;
    u64 a=A(0),teb=c->gs_base,head=teb+0x1a00,active=GET(teb+32,8);
    if(IS("ConvertThreadToFiber") || IS("CreateFiber")){
        int create=IS("CreateFiber");
        if(!create && active) return fail(m,1280);
        if(create && (!A(1) || a>m->capacity)) return fail(m,87);
        u64 h=w_alloc(m,sizeof(Fiber));
        if(!h) return fail(m,8);
        Fiber *f=(Fiber *)M(h,sizeof *f);
        f->owner=teb;f->data=create?A(2):a;
        if(create){
            u64 n=a>0x100000?(a+15)&~15ull:0x100000;
            f->stack=w_alloc(m,n);
            if(!f->stack){w_free(m,h);return fail(m,8);}
            f->low=f->stack;f->high=f->low+n;
            X64Cpu start;
            x64_init(&start);
            start.rcx=f->data;start.rip=A(1);start.rsp=f->high-40;start.gs_base=teb;
            PUT(start.rsp,8,0);
            memcpy(f->regs,&start,sizeof f->regs);
        }else PUT(teb+32,8,h);
        f->next=GET(head,8);PUT(head,8,h);return h;
    }
    int convert=IS("ConvertFiberToThread");
    if(convert) a=active;
    Fiber *f=lookup(m,a);
    if(!f) return fail(m,1281);
    if(IS("SwitchToFiber")){
        Fiber *old=lookup(m,active);
        if(!old || a==active) return fail(m,87);
        old->high=GET(teb+8,8);old->low=GET(teb+16,8);
        memcpy(old->fls,R(teb+0x1800,512),512);
        /* Resume after the import, including when both callers used one IAT slot. */
        c->rip=xpop(c,8);
        memcpy(old->regs,c,sizeof old->regs);
        u64 tsc=c->tsc,rng=c->rng;
        memcpy(c,f->regs,sizeof f->regs);c->tsc=tsc;c->rng=rng;
        memcpy(M(teb+0x1800,512),f->fls,512);
        PUT(teb+32,8,a);PUT(teb+8,8,f->high);PUT(teb+16,8,f->low);
        return c->rax;
    }
    if(convert && f->stack) return fail(m,87);
    if(!convert && active==a){if(m->working) m->yielded=2;else m->stopped=1;return 0;}
    if(convert) PUT(teb+32,8,0);
    u64 link=head;
    while(GET(link,8)!=a) link=GET(link,8)+8;
    PUT(link,8,f->next);
    if(!convert) for(u32 j=1;j<64;j++){
        u64 value=GET(a+offsetof(Fiber,fls)+8*j,8);
        if(value && m->d.destructors[j] && (m->d.fls_mask&(1ull<<j)))
            w_call(m,m->d.destructors[j],value,0,0,0);
    }
    w_free(m,f->stack);w_free(m,a);return 1;
}
