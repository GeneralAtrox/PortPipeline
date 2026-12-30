/* The VEH only recognizes the currently executing guest on this OS thread.
   Never call into translated code, allocate, or unwind from a VEH. The
   surrounding SEH frame leaves the generated part before guest dispatch. */
typedef struct FaultScope {
    Machine *m;
    EXCEPTION_RECORD *record;
    u64 address;
    u32 code,access;
} FaultScope;
static __declspec(thread) FaultScope *active_fault;

static LONG CALLBACK guest_fault(EXCEPTION_POINTERS *ep)
{
    FaultScope *s=active_fault;
    if(!s) return EXCEPTION_CONTINUE_SEARCH;
    EXCEPTION_RECORD *e=ep->ExceptionRecord;
    if((e->ExceptionCode!=EXCEPTION_ACCESS_VIOLATION && e->ExceptionCode!=EXCEPTION_GUARD_PAGE)
       || e->NumberParameters<2) return EXCEPTION_CONTINUE_SEARCH;
    Machine *m=s->m;
    u64 va=e->ExceptionInformation[1]-m->host;
    if(va-ARENA64>=m->capacity && va-m->base>=m->p->length)
        return EXCEPTION_CONTINUE_SEARCH;
    s->record=e;s->code=e->ExceptionCode;s->address=va;
    s->access=(u32)e->ExceptionInformation[0];
    return EXCEPTION_CONTINUE_SEARCH;
}

/* The checked mapper also handles low guest VAs. A host NULL dereference
   cannot masquerade as a guest NULL dereference, even inside a part. */
#define W64_CHECKED_FAULT 0xe0426401u
static void checked_fault(u32 code,u64 va,u32 access)
{
    FaultScope *s=active_fault;
    s->code=code;s->address=va;s->access=access;
    ULONG_PTR token=(ULONG_PTR)s;
    RaiseException(W64_CHECKED_FAULT,0,1,&token);
}
static int matches_fault(EXCEPTION_POINTERS *ep,FaultScope *scope)
{
    EXCEPTION_RECORD *e=ep->ExceptionRecord;
    if(e==scope->record || (e->ExceptionCode==W64_CHECKED_FAULT && e->NumberParameters==1 &&
                            e->ExceptionInformation[0]==(ULONG_PTR)scope))
        return EXCEPTION_EXECUTE_HANDLER;
    return EXCEPTION_CONTINUE_SEARCH;
}
static __declspec(noinline) void run_scoped(Machine *m,X64Fn *part)
{
    FaultScope scope={m,NULL,0,0,0},*previous=active_fault;
    u32 mx=_mm_getcsr();
    active_fault=&scope;
    __try {
        __try {part(&m->cpu);}
        __except(matches_fault(GetExceptionInformation(),&scope)) {
            _mm_setcsr(mx);
        }
    } __finally {active_fault=previous;}
    if(m->cpu.trap==1){
        m->cpu.trap=0;scope.code=EXCEPTION_INT_DIVIDE_BY_ZERO;
    }
    if(!scope.code) return;
    u32 remaining=m->left;
    m->left=m->depth=0;
    w_deliver(m,scope.code,scope.address,scope.access);
    m->left=remaining;
}

u8 *w_mapped(X64Cpu *c,u64 a,u32 n,int write)
{
    if(active_fault && active_fault->m==c->context){
        u8 *p=w_try_ptr(c->context,a,n,write);
        if(p) return p;
        u64 bad;
        /* The owner must consume guards and grow stacks between grants. */
        if(active_fault->m->pending_fault){
            active_fault->m->pending_fault->length=n;
            checked_fault(EXCEPTION_ACCESS_VIOLATION,a,(u32)write);
        }
        u32 code=w_page_fault(c->context,a,n,write,&bad);
        if(code) checked_fault(code,bad,(u32)write);
    }
    return w_ptr(c->context,a,n,write);
}
