/* A host landing belongs to the dispatcher, never to a transient shard.
 * Watcom executes its own save and restore instructions, including VERR.
 * Bind the guest return before the save and check it again on transfer. */
#include "w32_history.h"
#include "w32_loader.h"

typedef struct {
    WScope *owner;
    u32 buffer, ret, sp, resume, msvc;
} Binding;
typedef struct {
    WScope *scope;
    Binding slots[64];
    WReturn *returns; /* calls waiting for a guest return */
    u32 pc;
    u64 msvc; /* hashes of the return addresses bound by the MSVC form */
} Jumps;
static Jumps jumps[17];
void w_jump_cursor(Snapshot *s) { SAVE(jumps); }

static Jumps *current(void) { return jumps+w_thread->tid-1; }
static u64 mark(u32 ret) { return 1ull<<((ret*0x9e3779b1u)>>26); }

WReturn **w_returns(void) { return &current()->returns; }
WScope *w_scope_current(void) { return current()->scope; }

void w_scope_restore(WScope *s)
{
    while (current()->scope!=s) w_scope_end(current()->scope);
    memcpy(w_thread->depth,s->depth,sizeof w_thread->depth);
    w_thread->target=s->target; w_thread->site=s->site; w_thread->token=s->token;
    w_thread->fault_pc=0;
}

void w_scope_begin(WScope *s)
{
    s->owner=NULL;
    s->parent=current()->scope;
    s->target=w_thread->target; s->site=w_thread->site; s->token=w_thread->token;
    memcpy(s->depth,w_thread->depth,sizeof s->depth);
    current()->scope=s;
}

void w_scope_end(WScope *s)
{
    Jumps *j=current();
    if (!s || j->scope!=s) w_fail("jump scope",0);
    j->msvc=0;
    for (u32 i=0;i<64;++i) {
        Binding *b=j->slots+i;
        if (b->owner==s) b->owner=NULL;
        else if (b->owner && b->msvc) j->msvc|=mark(b->ret);
    }
    if (s->owner) w_thread->seh_depth-=(u32)w_seh_precise(s->owner);
    j->scope=s->parent;
}

static void bind_save(XbCpu *c,u32 resume,u32 buffer,u32 msvc)
{
    Jumps *j=current();
    Binding *slot=NULL;
    w_ptr(buffer,msvc ? 64 : 48,1);
    for (u32 i=0;i<64;++i) {
        Binding *b=j->slots+i;
        if (!b->owner) slot=b;
        else if (b->buffer==buffer) { slot=b; break; }
    }
    if (!slot || !j->scope) w_fail("unbound setjmp",buffer);
    Binding b={j->scope,buffer,rd32(c->esp),c->esp+4,resume,msvc};
    *slot=b;
    if (msvc) j->msvc|=mark(b.ret);
}

void w_bind_jump(XbCpu *c,u32 resume) { bind_save(c,resume,c->eax,0); }
void w_bind_msvc(XbCpu *c,u32 resume) { bind_save(c,resume,rd32(c->esp+4),1); }

/* The MSVC CRT finishes with JMP [EDX+14h] after restoring ESP. Only
 * transfer to a still-active CALL with the same buffer, cookie and FS. */
void w_msvc_transfer(XbCpu *c,u32 target)
{
    Jumps *j=current();
    /* Every indirect jump asks. Nearly none returns to a bound call. */
    if (!(j->msvc&mark(target))) return;
    for (u32 i=0;i<64;++i) {
        Binding *b=j->slots+i;
        if (!b->owner || !b->msvc || b->ret!=target) continue;
        w_thread->ret=target;
        w_jump_return(c);
        w_fail("stale longjmp",target);
    }
}

u32 w_landing(void) { return current()->pc; }

void w_jump_return(XbCpu *c)
{
    Jumps *j=current();
    int matched_pc=0;
    for (u32 i=0;i<64;++i) {
        Binding *b=j->slots+i;
        if (!b->owner) continue;
        if (b->ret==w_thread->ret) matched_pc=1;
        if (b->sp!=c->esp) continue; /* recursive activations at one call site */
        u32 p=b->buffer;
        if (b->ret!=w_thread->ret || (b->msvc ?
            c->edx!=p || rd32(p+32)!=0x56433230 || rd32(p+20)!=b->ret ||
            rd32(p+16)!=b->sp-4 || rd32(p+24)!=rd32(c->fs_base) :
            rd32(p+24)!=b->ret || rd32(p+28)!=b->sp || rd32(p+44)!=rd32(c->fs_base)))
            w_fail("invalid nonlocal return",b->buffer);
        if (w_thread->seh_busy) w_fail("nonlocal jump during exception search",b->ret);
        w_scope_restore(b->owner);
        if (!c->eax) c->eax=1;
        j->pc=b->resume;
        longjmp(b->owner->host,1);
    }
    if (matched_pc) w_fail("invalid nonlocal stack",c->esp);
}

/* Keep pointers to the suspended fiber's scopes separately from machine
 * snapshots. Fresh dispatchers rebuild their own scopes during replay. */
void w_jumps_park(int restore)
{
    static Jumps parked[17];
    if (restore>0) memcpy(jumps,parked,sizeof jumps);
    else {
        if (!restore) memcpy(parked,jumps,sizeof jumps);
        memset(jumps,0,sizeof jumps);
    }
}
