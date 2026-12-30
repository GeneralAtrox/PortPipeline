#include "rewind64.h"
#include "rewind_limits.h"
#include "scrub_pick.h"

/* File slots and small-state worker captures use the common PGSTATE
   container. Its u32 power-of-two allocator cannot grow past 2 GiB.
   Wide rewind uses ConsoleRewindOps and never enters that allocator. */
#define W64_SLOT_LIMIT (0x80000000ull-512)
/* The worker owns the reusable stage exclusively while calling save.
   A one-shot save, allocation change, or restore forces a fresh baseline.
   Check the stage generation too, since a freed address can be reused. */
static int save(SaveStateOut *out)
{
    static uintptr_t prior;
    static u64 stamp;
    u64 len=w_size64(&guest);
    if(!len || len>W64_SLOT_LIMIT || !save_state_begin(out,"W64",guest.vspace?5:4)) return 0;
    uintptr_t before=(uintptr_t)save_state_space(out,0);
    u8 *buf=save_state_space(out,(u32)(len+sizeof stamp));
    if(!buf) return 0;
    int reuse=prior && prior==before && prior==(uintptr_t)buf && !memcmp(buf,&stamp,sizeof stamp);
    prior=0;
    if(!w_checkpoint(&guest,buf+sizeof stamp,reuse)) return 0;
    stamp++;
    memcpy(buf,&stamp,sizeof stamp);
    prior=(uintptr_t)buf;
    return save_state_end(out);
}

static int refreshed(void);
static int load(const SaveStateIn *in)
{
    u32 len=0;
    const u8 *buf=save_state_find(in,"W64",5,&len);
    if(!buf) buf=save_state_find(in,"W64",4,&len);
    if(buf){
        if(len<8 || !w_restore(&guest,buf+8,len-8)) return 0;
    }else{
        buf=save_state_find(in,"W64",3,&len);
        if(!w_restore_v3(&guest,buf,len)) return 0;
    }
    return refreshed();
}
static int refreshed(void)
{
    if(audio) audio_out_clear(audio);
    pixels=NULL;
    if(guest.d.framebuffer){
        Machine *m=&guest;
        pw=m->d.width;ph=m->d.height;
        pixels=(u32 *)R(m->d.framebuffer,4ull*pw*ph);
        cpu_present_post(pixels,pw,ph,m->d.frames);
    }
    return !guest.cpu.trap;
}

static WHistory history64;
static void *wide_capture(u32 vb)
{
    (void)vb;
    WPoint *p=w_point_capture(&guest,&history64);
    if(!p) return NULL;
    /* The current image is the minimum working set even when one
       incompressible point exceeds the configured history allowance. */
    size_t limit=rewind_window_budget(rewind_seconds());
    while(history64.bytes>limit && rewind_evict_oldest()){}
    return p;
}
static int wide_restore(void *token)
{
    return w_point_restore(&guest,&history64,token) && refreshed();
}
static void wide_release(void *token)
{
    w_point_release(&history64,token);
    if(!history64.points) w_history_clear(&history64);
}
static const ConsoleRewindOps wide_ops={
    .capture=wide_capture,.restore=wide_restore,.release=wide_release
};

static void select_rewind(Machine *m)
{
    if(!console_rewind_ops && (m->vspace ||
       (!(m->d.frames%port_console.tick_hz) && rewind_enabled() && w_size64(m)>W64_SLOT_LIMIT)))
        console_rewind_ops=&wide_ops;
}

/* Fixed-clock verification doesn't use the interactive ring. Hold one
   independent token through the 35-frame replay, including GPU payloads. */
static void *verify_capture(int *wide)
{
    *wide=guest.vspace || w_size64(&guest)>W64_SLOT_LIMIT;
    if(*wide) return w_point_capture(&guest,&history64);
    size_t size;
    return save_state_rewind_snapshot(&size);
}
static int verify_restore(void *point,int wide)
{
    int ok=wide?wide_restore(point):save_state_apply(point);
    if(wide) wide_release(point);else save_state_free(point);
    return ok;
}
