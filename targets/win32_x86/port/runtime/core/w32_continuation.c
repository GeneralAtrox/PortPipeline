#include <windows.h>
#include "w32_loader.h"

/* A program can switch stacks itself: Fable copies a script's saved frames
 * back, exchanges ESP and returns into them. The routine that was resumed
 * then yields by returning to a CALL whose host frame is still waiting below.
 * Every guest register and stack slot is in guest state at that point, so the
 * host frames in between are spent and the waiting one simply goes on. */
struct WReturn {
    jmp_buf host;
    WReturn *parent;
    WScope *scope;
    u32 expected, target, site, token, depth[32];
};

/* A frame that a nonlocal transfer passed over lies below this one. */
static WReturn **top_above(const void *frame)
{
    WReturn **top=w_returns();
    while (*top && (uintptr_t)*top<(uintptr_t)frame) *top=(*top)->parent;
    return top;
}

static void rejoin(WReturn *f)
{
    WThread *t=w_thread;
    if (t->seh_busy) return;
    for (WReturn *r=f->parent;r && r->expected;r=r->parent) {
        if (r->expected!=t->ret) continue;
        while (w_scope_current()!=r->scope) w_scope_end(w_scope_current());
        memcpy(t->depth,r->depth,sizeof t->depth);
        t->target=r->target; t->site=r->site; t->token=r->token;
        t->fault_pc=0;
        *w_returns()=r;
        /* No frame in between has a handler, so restore without unwinding. */
        ((_JUMP_BUFFER *)r->host)->Frame=0;
        longjmp(r->host,1);
    }
}

/* Host code between a callback and the guest below it must finish. */
u32 w_bounded_call(XbCpu *c,u32 target)
{
    WReturn f={0};
    WReturn **top=top_above(&f);
    f.parent=*top;
    *top=&f;
    xb_call(c,target);
    *w_returns()=f.parent;
    return w_thread->ret;
}

/* Consume one guest RET at a time. A computed tail transfer can leave
 * several more guest continuations above the caller's original return. */
void w_continue(XbCpu *c,u32 expected)
{
    WReturn f;
    if (w_thread->ret==expected) return;
    WReturn **top=top_above(&f);
    f.parent=*top;
    f.scope=w_scope_current();
    f.expected=expected;
    f.target=w_thread->target; f.site=w_thread->site; f.token=w_thread->token;
    memcpy(f.depth,w_thread->depth,sizeof f.depth);
    *top=&f;
    if (!setjmp(f.host)) while (w_thread->ret!=expected) {
        w_jump_return(c);
        rejoin(&f);
        u32 pc=w_thread->ret;
        if (!w_code_page(pc)) w_fail("invalid return continuation",pc);
        xb_tick(c,c->esp);
        w_execute(c,pc);
    }
    *w_returns()=f.parent;
}
