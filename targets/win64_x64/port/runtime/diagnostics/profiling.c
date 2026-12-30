/* DbgHelp symbols remain owned by core/debug_info. Offline Tracy allocation
   and lock tokens are guest objects. No profiler connection or GPU capture. */
#include "extensions.h"

typedef struct Profile {
    u64 allocations[128],locks[64];
    u32 allocator,attempts;
} Profile;

static u64 reserve(Machine *m,u64 *slots,u32 count,u64 size)
{
    for(u32 i=0;i<count;i++) if(!slots[i]){
        slots[i]=w_alloc(m,size);
        return slots[i];
    }
    return failed(m,8);
}
static u64 release(Machine *m,u64 *slots,u32 count,u64 a)
{
    if(!a) return 0;
    for(u32 i=0;i<count;i++) if(slots[i]==a){
        slots[i]=0;
        w_free(m,a);
        return 0;
    }
    return failed(m,6);
}

u64 w_profiling(Machine *m,const char *name)
{
    if(!strncmp(name,"GFSDK_Aftermath_",16)){
        if(IS("GFSDK_Aftermath_DX11_CreateContextHandle") && w_try_ptr(m,A(1),8,1))
            PUT(A(1),8,0);
        return 0xbad00000u; /* GFSDK_Aftermath_Result_Fail */
    }
    if(!strncmp(name,"?Px",3)) return 0;
    Profile *p=extension(m,X_PROFILING,sizeof *p);
    if(!p) return 0;
    if(!strncmp(name,"?GetThreadHandle@",17)) return (u32)m->working+1;
    if(!strncmp(name,"?InitAllocator@",15)){p->allocator=1;return 0;}
    if(!strncmp(name,"?ProfilerAllocatorAvailable@",28)) return p->allocator;
    if(!strncmp(name,"?StartupProfiler@",17)){p->attempts++;return 0;}
    if(!strncmp(name,"?rpmalloc@",10)){
        p->allocator=1;
        return reserve(m,p->allocations,128,A(0));
    }
    if(!strncmp(name,"?rpfree@",8)) return release(m,p->allocations,128,A(0));
    if(IS("___tracy_announce_lockable_ctx")) return reserve(m,p->locks,64,16);
    if(IS("___tracy_terminate_lockable_ctx")) return release(m,p->locks,64,A(0));
    if(strstr(name,"lockable_ctx")){
        for(int j=0;j<64;j++) if(A(0) && p->locks[j]==A(0)){
            if(IS("___tracy_after_lock_lockable_ctx")) PUT(A(0),4,1);
            if(IS("___tracy_after_unlock_lockable_ctx")) PUT(A(0),4,0);
            return 0; /* no active trace */
        }
        return failed(m,6);
    }
    /* Unavailable profiler and token, disabled source locations and zones.
       The Win64 eight-byte zone context returns inactive in RAX. */
    return 0;
}
