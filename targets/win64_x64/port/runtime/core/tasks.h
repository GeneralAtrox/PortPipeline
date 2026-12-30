/* All addresses refer to the guest arena. Zero task slots are inactive. */
typedef struct Callback {
    u64 handle,queue,event,due,fn,arg;
    u32 period,once;
} Callback;
typedef struct Apc {u64 target,fn,arg,time;} Apc;
/* A pool registration survives individual firings. The worker handle
   identifies a queued/running callback until cooperative dispatch retires it. */
typedef struct Pool {
    u64 handle,fn,arg,event,due,worker;
    u32 period,wait,closing;
} Pool;
typedef struct Tasks {
    Pool pool[64];
    Callback calls[64];
    Apc apc[64];
    u64 queues[16],first,last;
    u32 serial,count,priority,mode[WORKERS64+1],guarantee[WORKERS64+1];
} Tasks;
static inline Tasks *tasks(Machine *m,int create)
{
    u64 slot=m->d.scratch+W_TASKS,p=GET(slot,8);
    if(!p && create){p=w_alloc(m,sizeof(Tasks));PUT(slot,8,p);}
    return p?(Tasks *)M(p,sizeof(Tasks)):NULL;
}
