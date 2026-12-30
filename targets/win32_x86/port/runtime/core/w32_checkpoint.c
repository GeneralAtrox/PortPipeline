/* In-process checkpoints only. Rejoin each fiber on its own stack at an
 * identical call chain. Never copy the opaque Windows fiber structure. */
#include <windows.h>
#include "w32_history.h"
#include "w32_threads.h"
#include "w32_loader.h"
enum { MAX_DEPTH=128 };
typedef struct {
    CONTEXT cpu;
    ULONG_PTR top;
    void *fiber,*trace[MAX_DEPTH];
    USHORT depth;
    u8 *stack;
} Landing;

typedef struct Checkpoint {
    struct Checkpoint *next;
    Snapshot state;
    size_t size;
    u64 epoch;
    u32 frame,mask;
    Landing landing[1]; /* primary, then started workers in thread order */
} Checkpoint;

static Landing parked[17],*probe;
static void *control;
static Checkpoint *latest;
static size_t held;
static volatile int returning;
static Landing *pending;
static int barrier;

void w_checkpoint_barrier(void) { if (!w_replaying) barrier=1; }

size_t w_checkpoint_bytes(void) { return held+w_pages_bytes(); }

/* The budget limits changes. On a host with room, the first copy of a large
 * game's memory comes on top: every later checkpoint shares it. */
static size_t base;
size_t w_checkpoint_base(void) { return base; }

static size_t allowance(void)
{
    MEMORYSTATUSEX m={.dwLength=sizeof m};
    size_t n=w_pages_base();
    return GlobalMemoryStatusEx(&m) && n<=m.ullTotalPhys/8 && (latest || n<=m.ullAvailPhys/3) ? n : 0;
}

static long long since(LARGE_INTEGER start)
{
    LARGE_INTEGER now,hz;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&hz);
    return (now.QuadPart-start.QuadPart)*1000000/hz.QuadPart;
}

static void describe(Landing *p)
{
    ULONG_PTR low;
    GetCurrentThreadStackLimits(&low,&p->top);
    p->fiber=GetCurrentFiber();
    p->depth=CaptureStackBackTrace(0,MAX_DEPTH,p->trace,NULL);
    if (p->depth==MAX_DEPTH || p->cpu.Rsp<low || p->cpu.Rsp>=p->top ||
        p->top-p->cpu.Rsp>1048576) p->depth=0;
}

/* Enter from a deeper frame, below both identical RSPs. */
static __declspec(noinline) void resume(Landing *p)
{
    pending=NULL;
    returning=1;
    memcpy((void *)p->cpu.Rsp,p->stack,p->top-p->cpu.Rsp);
    RtlRestoreContext(&p->cpu,NULL);
    returning=0;
}

/* Ordinary yields pay one branch. The supervisor can request the current
 * continuation without executing any more guest instructions. Restore
 * immediately (even for indefinite waits), before history can evict it. */
__declspec(noinline) void w_worker_switch(void *next)
{
    SwitchToFiber(next);
    while (probe) {
        if (pending) {
            resume(pending);
            w_fail("worker restore returned",0);
        }
        RtlCaptureContext(&probe->cpu);
        if (returning) returning=0;
        else describe(probe);
        SwitchToFiber(control);
    }
}

static int workers(void)
{
    u32 n=1;
    for (u32 i=1;i<17;++i) if (w_worker_mask&(1u<<i)) {
        probe=parked+n++;
        SwitchToFiber(threads[i].fiber);
        probe=NULL;
        if (!parked[n-1].depth || parked[n-1].fiber!=threads[i].fiber) return 0;
    }
    return (int)n;
}

static int eligible(void)
{
    if (barrier || w_loader_lock || w_thread!=threads || w_playback || !w_pack_checkpoint()) return 0;
    for (u32 i=0;i<17;++i) if (threads[i].seh_busy) return 0;
    return 1;
}

__declspec(noinline) void w_checkpoint_park(void *supervisor)
{
    if (!w_replaying) {
        control=supervisor;
        parked->depth=0;
        if (eligible()) {
            RtlCaptureContext(&parked->cpu);
            if (returning) { returning=0; return; }
            describe(parked);
        }
        barrier=0;
    }
    SwitchToFiber(supervisor);
    if (pending) {
        resume(pending);
        w_fail("checkpoint resume returned",0);
    }
}

/* One state buffer kept warm for the next checkpoint: first touch of new
 * memory costs more than filling it. Quiet frames touch a part each. */
static struct { u8 *bytes; size_t capacity,touched,want; } ready;
static long long took; /* longest preparation in a quiet frame */

void w_checkpoint_ready(u32 left)
{
    if (!parked->depth || !eligible()) return;
    enum { PART=1<<20 };
    LARGE_INTEGER start;
    QueryPerformanceCounter(&start);
    w_pages_ready(left);
    long long us=since(start);
    if (us>took) took=us;
    if (!ready.bytes && ready.want) {
        ready.bytes=malloc(ready.want);
        ready.capacity=ready.bytes ? ready.want : 0;
        ready.touched=0;
    }
    if (ready.touched<ready.capacity) {
        size_t n=ready.capacity-ready.touched;
        if (n>PART) n=PART;
        memset(ready.bytes+ready.touched,0,n);
        ready.touched+=n;
    }
}

/* One that cannot be made has nothing to wait for. */
int w_checkpoint_settled(void) { return !parked->depth || !eligible() || w_pages_settled(); }

static void discard(Checkpoint **slot)
{
    Checkpoint *q=*slot;
    *slot=q->next;
    held-=q->size+q->state.capacity;
    w_gpu_drop(&q->state);
    w_pages_drop(q->state.pages);
    if (q->state.capacity>ready.capacity) {
        free(ready.bytes);
        ready.bytes=q->state.bytes;
        ready.capacity=ready.touched=q->state.capacity;
    } else free(q->state.bytes);
    free(q);
}

void w_checkpoint_trim(u32 first,u32 last)
{
    for (Checkpoint **slot=&latest;*slot;) {
        if ((*slot)->frame<first || (*slot)->frame>last) discard(slot);
        else slot=&(*slot)->next;
    }
}

void w_checkpoint_record(u32 oldest,size_t budget)
{
    w_checkpoint_trim(oldest,w_frames);
    if (!parked->depth || !budget || !eligible()) {
        if (w_trace) fprintf(stderr,"checkpoint skipped frame=%u ineligible\n",w_frames);
        return;
    }
    base=allowance();
    if (!base && w_pages_base()>budget) {
        /* It would be copied whole, dropped at once and copied again. */
        if (w_trace) fprintf(stderr,"checkpoint skipped frame=%u larger than the budget\n",w_frames);
        return;
    }
    LARGE_INTEGER start;
    long long gpu;
    QueryPerformanceCounter(&start);
    int count=workers();
    if (!count) return;
    size_t header=sizeof(Checkpoint)+(count-1)*sizeof(Landing),size=header;
    for (int i=0;i<count;++i) size+=parked[i].top-parked[i].cpu.Rsp;
    if (size>budget) return;
    Checkpoint *q=calloc(1,size);
    if (!q) return;
    q->size=size;
    if (!w_gpu_save(&q->state,&q->size)) {
        if (w_trace) fprintf(stderr,"checkpoint refused frame=%u GPU state\n",w_frames);
        free(q);
        return;
    }
    gpu=since(start);
    u8 *stack=(u8 *)q+header;
    for (int i=0;i<count;++i) {
        Landing *p=q->landing+i;
        *p=parked[i];
        p->stack=stack;
        size_t bytes=p->top-p->cpu.Rsp;
        memcpy(stack,(void *)p->cpu.Rsp,bytes);
        stack+=bytes;
    }
    q->mask=w_worker_mask;
    q->epoch=w_fiber_epoch;
    q->frame=w_frames;
    q->next=latest;
    q->state.pages=w_pages_new(latest ? latest->state.pages : NULL);
    q->state.bytes=ready.bytes; q->state.capacity=ready.capacity;
    ready.bytes=NULL; ready.capacity=ready.touched=0;
    w_machine(&q->state,0);
    ready.want=q->state.at+(1<<20);
    held+=q->size+q->state.capacity;
    latest=q;
    if (w_trace) {
        fprintf(stderr,"checkpoint frame=%u us=%lld bytes=%zu gpu=%lld/%zu state=%zu ready=%lld",w_frames,
                since(start),w_checkpoint_bytes(),gpu,q->size,q->state.at,took);
        w_pages_report();
        took=0;
    }
    while (latest && w_checkpoint_bytes()>budget+base) {
        Checkpoint **slot=&latest;
        while ((*slot)->next) slot=&(*slot)->next;
        discard(slot);
    }
}

int w_checkpoint_seek(u32 target)
{
    if (!parked->depth || !eligible()) return 0;
    int count=workers();
    if (!count) return 0;
    for (Checkpoint *q=latest;q;q=q->next) {
        if (q->frame<w_first_point() || q->frame>target || q->epoch!=w_fiber_epoch ||
            q->mask!=w_worker_mask) continue;
        int i=0;
        for (;i<count;++i) {
            Landing *p=q->landing+i,*live=parked+i;
            if (p->fiber!=live->fiber || p->cpu.Rsp!=live->cpu.Rsp || p->top!=live->top ||
                p->depth!=live->depth || memcmp(p->trace,live->trace,p->depth*sizeof(void *))) break;
        }
        if (i!=count) continue;
        if (!w_gpu_compatible(&q->state)) continue;
        w_checkpoint_trim(w_first_point(),q->frame);
        w_clock_reset(0);
        w_replaying=1;
        w_machine(&q->state,1);
        for (i=1;i<count;++i) {
            probe=parked+i;
            pending=q->landing+i;
            SwitchToFiber(probe->fiber);
            probe=NULL;
        }
        pending=q->landing;
        if (w_trace) fprintf(stderr,"checkpoint resume=%u target=%u\n",w_frames,target);
        return 1;
    }
    return 0;
}
