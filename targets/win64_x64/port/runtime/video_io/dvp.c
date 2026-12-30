/* No host GPU DMA. A failed initialization never establishes a binding. */
#include "extensions.h"

typedef struct Dvp {
    u32 attempts,closes,queries,last_status;
    u64 last_device;
} Dvp;

u64 w_video_io(Machine *m,const char *name)
{
    Dvp *d=extension(m,X_VIDEO,sizeof *d);
    if(!d) return 1;
    u32 status=2; /* DVP_STATUS_UNSUPPORTED */
    if(!strncmp(name,"?dvpInit",8) || !strncmp(name,"?dvpClose",9)){
        d->last_device=A(0);
        if(name[4]=='I') d->attempts++;else d->closes++;
    }else if(!strncmp(name,"?dvpGetRequiredConstants",24)){
        d->queries++;
        d->last_device=A(6);
        for(int j=0;j<6;j++) if(w_try_ptr(m,A(j),4,1)) PUT(A(j),4,0);
    }else if(!strncmp(name,"?dvpCreate",10) || !strncmp(name,"?dvpImport",10)){
        u64 out=A(strstr(name,"External")?2:1);
        if(w_try_ptr(m,out,8,1)) PUT(out,8,0);
    }
    d->last_status=status;
    return status;
}
