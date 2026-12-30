/* Nothing here is serialized. A completed grant leaves all guest state in
   Machine.cpu and Device.jobs, the same representation as the serial path. */
#pragma once
typedef struct WPendingFault {u64 va;u32 code,access,length,error;} WPendingFault;
typedef struct WPark {X64Cpu cpu;u64 error;} WPark;
typedef struct WLive {
    void (*close)(Machine *);
    u32 (*run)(Machine *,u32);
    struct WLane *lane[WORKERS64+1];
    int (*record)(Machine *);
    Machine *owner;
    u8 *imports;
    void *bin_lock[BINS64],*sync_lock[1024];
    void (*publish)(Machine *);
    volatile long resets;
    u32 cursor,clock_ms;
    u64 clock_start,frequency,generation;
    volatile long running;
    void (*idle)(u32);
    u64 parked; /* slots with a pending fault, exit or native continuation */
} WLive;

#ifdef W64_PORT
static inline void w_deliver(Machine *m,u32 code,u64 va,u32 access)
{
    WPendingFault *f=m->pending_fault;
    if(!f){w_hardware(m,code,va,access);return;}
    f->code=code;f->va=va;f->access=access;
}
#endif
void w_activate(Machine *,int,WPark *);
u32 w_park(Machine *,int,const WPark *);
int w_live_option(int,char **);
int w_live_open(Machine *,void (*idle)(u32));
u32 w_live_run(Machine *,u32);
u32 w_live_pass(Machine *,u32,int);
void w_live_idle(Machine *);
void w_live_delay(Machine *,u32);
int w_lane_bind(Machine *);
int w_lane_import(Machine *);
void w_heap_publish(Machine *);
int w_wanted(Machine *,u64,int);
