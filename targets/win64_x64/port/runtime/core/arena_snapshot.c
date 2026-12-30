/* W64 v4. The reusable worker stage is a complete snapshot. Update it
   in place at safe points. Packed states have no references to the stage,
   earlier checkpoints, or host pointers. A fixed permission table keeps
   committed page offsets stable across normal heap growth. */
#include "space.h"
#include <windows.h>

#define REGS offsetof(X64Cpu,context)
_Static_assert(offsetof(Device,turn)%8==4 && offsetof(Device,turn)+4==sizeof(Device),
               "preserve the zero-filled tail of the v3/v4 Device");
static u64 pages(u64 brk){return (brk-ARENA64+4095)>>12;}
static int live(u8 p){return p<PAGE_STACK_RESERVE64;}

static u64 bytes(const u8 *map,u64 count)
{
    u64 n=0;
    for(u64 i=0;i<count;i++) n+=map[i]<PAGE_FREE64;
    return n<<12;
}
u64 w_committed(Machine *m)
{
    u64 count=pages(m->d.brk);
    if(!m->d.restricted) return count<<12;
    u64 n=0;
    for(u64 i=0;i<count;i++) n+=live(m->permissions[i]);
    return n<<12;
}
static u64 image_bytes(Machine *m)
{
    u64 n=0;
    for(u32 i=0;i<m->p->nsec;i++){
        const WSection *s=m->p->sections+i;
        if(s->flags&IMAGE_SCN_MEM_WRITE) n+=s->end-s->start;
    }
    return n;
}
static u64 prefix(Machine *m){return REGS+sizeof(Device)+image_bytes(m);}
/* Parked workers are complete in Device and RAM. During a turn or nested
   call the caller's registers still live on the host stack. Reject before
   querying GPU size, allocating a stage, or consuming any write marks. */
static int boundary(const Machine *m)
{
    return !m->pending_fault && (!m->live || !m->live->running) &&
        !m->working && !m->callbacks && !m->depth && !m->left;
}
/* V5 keeps the v4 arena unchanged after an optional far-space section.
   All offsets are from the start of this self-contained byte stream. */
#define MAGIC5 0x3550414e53343657ull
typedef struct Layout { u64 magic,arena,gpu,total; } Layout;
static int layout(Machine *m,Layout *h)
{
    if(!boundary(m) || m->cpu.trap) return 0;
    u64 count=pages(m->d.brk),far_bytes=w_space_bytes(m->vspace);
    u64 ram=m->d.restricted?bytes(m->permissions,count):count<<12;
    u64 n=prefix(m)+(m->capacity>>12)+ram,gpu=m->gpu_size?m->gpu_size(m):0;
    if(far_bytes==UINT64_MAX || gpu>UINT64_MAX-sizeof *h-far_bytes-n) return 0;
    h->magic=MAGIC5;
    h->arena=far_bytes || n+gpu>=0x7ffffe00ull?sizeof *h+far_bytes:0;
    h->gpu=h->arena+n;h->total=h->gpu+gpu;
    return 1;
}
u64 w_size64(Machine *m)
{
    Layout h;
    return layout(m,&h)?h.total:0;
}
/* Checked adapter for the original small-buffer callers. */
u32 w_size(Machine *m)
{
    u64 n=w_size64(m);
    return n>UINT32_MAX?0:(u32)n;
}

/* A decommit can erase a write mark and a recommit can silently zero
   the same page, even with identical permissions at the next checkpoint. */
void w_forget_pages(Machine *m)
{
    if(m->watch) m->watch->valid=0;
}

/* The large-state provider shares unchanged 64 KiB blocks between points. */
static void changed(WWatch *w,const u8 *p,u64 n)
{
    if(w && w->changes && n){
        u64 off=(uintptr_t)p-w->stage;
        memset(w->changes+(off>>16),1,((off+n-1)>>16)-(off>>16)+1);
    }
}
static int transfer(WWatch *watch,u8 *dst,u8 *src,u64 size,int load,int reuse)
{
    if(!size) return 1;
    if(load) memcpy(src,dst,size);
    else if(!reuse) changed(watch,dst,size);
    if(!watch){
        if(!load) memcpy(dst,src,size);
        return 1;
    }
    u64 start=(u64)src,aligned=start&~4095ull,limit=start+size;
    u64 span=((limit+4095)&~4095ull)-aligned;
    if(reuse){
        ULONG_PTR n=span>>12;
        if(n>watch->capacity){
            void **list=realloc(watch->list,n*sizeof(void *));
            if(list){watch->capacity=n;watch->list=list;}
        }
        ULONG granularity=0;
        if(n<=watch->capacity && !GetWriteWatch(WRITE_WATCH_FLAG_RESET,(void *)aligned,
                span,watch->list,&n,&granularity) && granularity==4096){
            for(u64 j=0;j<n;j++){
                u64 a=(u64)watch->list[j],lo=max(a,start),hi=min(a+4096,limit);
                if(hi<=lo){changed(watch,dst,size);memcpy(dst,src,size);return 0;}
                changed(watch,dst+(lo-start),hi-lo);
                memcpy(dst+(lo-start),src+(lo-start),hi-lo);
            }
            return 1;
        }
    }
    if(!load){changed(watch,dst,size);memcpy(dst,src,size);}
    return !ResetWriteWatch((void *)aligned,span);
}

/* Commit missing runs before changing guest state. Leave common runs
   mapped. A failed commit rolls back only newly acquired pages. */
static int reconcile(Machine *m,const u8 *map,u64 count,u64 old,int acquire)
{
    u64 end=acquire?count:old;
    for(u64 i=0;i<end;){
        int was=i<old && live(m->permissions[i]),now=i<count && live(map[i]);
        if(now!=acquire || was==now){i++;continue;}
        u64 first=i++;
        while(i<end && was==(i<old && live(m->permissions[i])) &&
              now==(i<count && live(map[i]))) ++i;
        u8 *p=m->ram+(first<<12);
        u64 size=(i-first)<<12;
        if(acquire){
            if(!VirtualAlloc(p,size,MEM_COMMIT,PAGE_READWRITE)){
                for(u64 j=0;j<first;j++) if(live(map[j]) && (j>=old || !live(m->permissions[j])))
                    VirtualFree(m->ram+(j<<12),4096,MEM_DECOMMIT);
                return 0;
            }
        }else if(!VirtualFree(p,size,MEM_DECOMMIT)) return 0;
    }
    return 1;
}

/* A huge sparse reservation can have gigabytes committed but never
   accessed. Windows scans page tables even for empty write-watch ranges.
   Coalesce exposed tiles and query only those ranges on a stable layout. */
static void refresh(WWatch *w,VSpace *v,u8 *dst,u64 offset,u64 size)
{
    u64 end=offset+size;
    for(u64 a=offset;a<end;){
        u64 first=a;
        int exposed=v->exposed[a>>20];
        do{a=min(end,((a>>20)+1)<<20);}while(a<end && v->exposed[a>>20]==exposed);
        if(exposed && !transfer(w,dst+(first-offset),v->ram+first,a-first,0,1)) w->revision=0;
    }
}

static int save_space(VSpace *v,u8 *buf,WWatch *watch,int reuse)
{
    if(!v) return 1;
    u64 count=v->count;
    reuse=reuse && watch->revision==v->revision;
    if(watch) watch->revision=v->revision;
    u64 metadata=16+count*sizeof(SpaceRegion)+v->nruns*sizeof(SpaceRun);
    if(!reuse){
        changed(watch,buf,metadata);
        memcpy(buf,&count,8);memcpy(buf+8,&v->nruns,8);
        memcpy(buf+16,v->list,count*sizeof(SpaceRegion));
        if(v->nruns) memcpy(buf+16+count*sizeof(SpaceRegion),v->runs,v->nruns*sizeof(SpaceRun));
    }
    buf+=metadata;
    for(u64 j=0;j<v->nruns;j++){
        SpaceRun r=v->runs[j];
        if(r.protection==PAGE_RESERVED64) continue;
        u8 *p=v->ram+(r.start-VSPACE64);
        DWORD old=0,unused;
        /* DMA writes need not set CPU write-watch bits. Shared heaps
           are captured after the GPU drain, even if the CPU was idle. */
        int shared=r.start-VSPACE64>=v->size/5*4;
        if(!reuse || shared || r.protection==PAGE_READWRITE || r.protection==PAGE_EXECUTE_READWRITE){
            if((r.protection==PAGE_NOACCESS || r.protection==PAGE_EXECUTE) &&
               !VirtualProtect(p,r.size,PAGE_READONLY,&old)) return 0;
            if(reuse && !shared) refresh(watch,v,buf,r.start-VSPACE64,r.size);
            else if(!transfer(watch,buf,p,r.size,0,0) && watch) watch->revision=0;
            if(old && !VirtualProtect(p,r.size,old,&unused)) return 0;
        }
        buf+=r.size;
    }
    return 1;
}

static int snapshot(Machine *m,u8 *buf,int load,u64 length,int reuse,int legacy,u8 *changes)
{
    if(!boundary(m) || (!load && m->cpu.trap)) return 0;
    u64 pre=legacy?REGS+sizeof(Device)+m->p->length:prefix(m);
    if(!buf || length<pre) return 0;
    u8 *start=buf;
    Layout h={0};
    if(load){
        if(!legacy) memcpy(&h.magic,buf,8);
        if(h.magic==MAGIC5){
            memcpy(&h,buf,sizeof h);
            if(h.arena<sizeof h || h.gpu<h.arena || h.gpu-h.arena<pre || h.total<h.gpu ||
               (length!=UINT64_MAX && h.total!=length) ||
               !w_space_validate(m->vspace,buf+sizeof h,h.arena-sizeof h)) return 0;
            length=h.gpu-h.arena;
        }else if(m->vspace && m->vspace->count) return 0;
    }else if(!layout(m,&h)) return 0;
    buf+=h.arena;
    u64 brk=m->d.brk,old=pages(brk);
    if(load) memcpy(&brk,buf+REGS,sizeof brk);
    if(brk<HEAP64 || brk>ARENA64+m->capacity) return 0;
    u64 count=pages(brk),table=legacy?count:m->capacity>>12;
    if(length<pre+table) return 0;
    u8 *map=buf+pre;
    if(!m->watch) m->watch=calloc(1,sizeof(WWatch));
    WWatch *watch=m->watch;
    reuse=reuse && watch && watch->valid && count>=watch->count && watch->stage==(uintptr_t)start;
    if(changes && !watch) return 0;
    if(watch){watch->stage=(uintptr_t)start;watch->changes=changes;}
    w_forget_pages(m);
    if(load){
        ++m->generation;
        u64 needed=pre+table+bytes(map,count);
        if(length<needed || (h.arena && length!=needed)) return 0;
        u32 restricted=0,saved;
        for(u64 i=0;i<count;i++){
            u8 p=map[i];
            if(i<pages(HEAP64) && p && (i>=pages(STACK64) || p>=PAGE_FREE64)) return 0;
            if(p && p!=PAGE_READWRITE) ++restricted;
        }
        memcpy(&saved,buf+REGS+offsetof(Device,restricted),sizeof saved);
        if(saved!=restricted) return 0;
        if(m->before_restore) m->before_restore(m);
        if(h.arena && !w_space_restore(m->vspace,start+sizeof h,h.arena-sizeof h)) return 0;
        if(old!=count || memcmp(map,m->permissions,count)){
            if(!reconcile(m,map,count,old,1) || !reconcile(m,map,count,old,0)) return 0;
        }
        if(old>count) memset(m->permissions+count,0,old-count);
        memcpy(m->permissions,map,count);
        memcpy(&m->cpu,buf,REGS);memcpy(&m->d,buf+REGS,sizeof(Device));
        m->posted=(int)(m->d.turn&1);
        m->yielded=(int)((m->d.turn>>1)&3);
        m->d.turn=0;
        m->committed=ARENA64+(count<<12);
    }else{
        for(int j=3;j<FILES64;j++){
            if(!m->files[j]){m->d.open[j]=0;continue;}
            if(m->d.open[j]>2) continue; /* Directory handles have no seek position. */
            s64 pos=_ftelli64(m->files[j]);
            if(pos<0) return 0;
            m->d.filepos[j]=(u64)pos;
        }
        if(m->capture_gpu && !m->capture_gpu(m)) return 0;
        if(reuse && h.arena){
            Layout prior;
            memcpy(&prior,start,sizeof prior);
            if(prior.arena!=h.arena || prior.magic!=MAGIC5) reuse=0;
        }
        if(reuse && memcmp(map,m->permissions,watch->count)) reuse=0;
        if(h.arena){
            changed(watch,start,sizeof h);memcpy(start,&h,sizeof h);
            if(!save_space(m->vspace,start+sizeof h,watch,reuse)) return 0;
        }
        changed(watch,buf,REGS+sizeof(Device));
        changed(watch,map,reuse?count:table);
        memcpy(buf,&m->cpu,REGS);memcpy(buf+REGS,&m->d,sizeof(Device));
        /* A worker may post again while desktop drains the previous frame.
           Preserve that event and the main thread's pending import retry. */
        u32 turn=(u32)m->posted|((u32)m->yielded<<1);
        memcpy(buf+REGS+offsetof(Device,turn),&turn,sizeof turn);
        memcpy(map,m->permissions,count);
        if(!reuse) memset(map+count,0,table-count);
    }
    buf+=REGS+sizeof(Device);
    int valid=1;
    if(legacy){
        w_seal(m,1);memcpy(m->image,buf,m->p->length);w_seal(m,0);
    }else for(u32 i=0;i<m->p->nsec;i++){
        const WSection *s=m->p->sections+i;
        if(!(s->flags&IMAGE_SCN_MEM_WRITE)) continue;
        u64 n=s->end-s->start;
        /* Sections can share an edge page. Copy those fragments directly,
           and watch the aligned interior even for odd-sized .bss ranges. */
        u8 *src=m->image+s->start;
        u64 head=min(n,(4096-((uintptr_t)src&4095))&4095);
        u64 end=head+((n-head)&~4095ull);
        valid&=transfer(watch,buf,src,head,load,0);
        valid&=transfer(watch,buf+head,src+head,end-head,load,reuse);
        valid&=transfer(watch,buf+end,src+end,n-end,load,0);
        buf+=n;
    }
    buf=map+table;
    /* Uploads harvest write watch between captures. Replay their unique
       page offsets while the packed layout still matches the prior stage. */
    if(watch && watch->used){
        if(reuse && !m->d.restricted) for(u32 j=0;j<watch->used;j++){
            u32 page=watch->pending[j];
            if(page>=watch->count) continue;
            changed(watch,buf+((u64)page<<12),4096);
            memcpy(buf+((u64)page<<12),m->ram+((u64)page<<12),4096);
        }
        if(reuse && m->d.restricted){
            u8 *dst=buf;
            for(u64 i=0;i<watch->count;i++) if(map[i]<PAGE_FREE64){
                if(live(map[i]) && watch->marked[i]){changed(watch,dst,4096);memcpy(dst,m->ram+(i<<12),4096);}
                dst+=4096;
            }
        }
        while(watch->used) watch->marked[watch->pending[--watch->used]]=0;
    }
    for(u64 i=0;i<count;){
        /* Reserve fixed, deterministic slots for stack growth. Never touch
           the decommitted host range while saving or restoring it. */
        if(map[i]==PAGE_STACK_RESERVE64){
            u64 first=i++;
            while(i<count && map[i]==PAGE_STACK_RESERVE64) ++i;
            if(!load && !reuse){changed(watch,buf,(i-first)<<12);memset(buf,0,(i-first)<<12);}
            buf+=(i-first)<<12;continue;
        }
        if(!live(map[i])){i++;continue;}
        u64 first=i++;
        if(!m->d.restricted) i=count;
        else while(i<count && live(map[i])) ++i;
        u64 common=reuse && first<watch->count?min(i,watch->count):first;
        if(first<common)
            valid&=transfer(watch,buf,m->ram+(first<<12),(common-first)<<12,0,1);
        if(common<i)
            valid&=transfer(watch,buf+((common-first)<<12),m->ram+(common<<12),(i-common)<<12,load,0);
        if(load && m->dirty_pages) memset(m->dirty_pages+first,1,i-first);
        buf+=(i-first)<<12;
    }
    if(load && length!=UINT64_MAX){
        u64 gpu=m->gpu_size?m->gpu_size(m):0;
        if(gpu!=(h.arena?h.total-h.gpu:length-((u64)(buf-map)+pre))) return 0;
    }
    if(!load) changed(watch,buf,h.total-h.gpu);
    if(m->gpu_io){
        m->reuse_gpu=reuse;
        int ok=m->gpu_io(m,buf,load);
        m->reuse_gpu=0;
        if(!ok) return 0;
    }
    if(load && m->restore_gpu && !m->restore_gpu(m)) return 0;
    if(load && !w_reopen(m)) return 0;
#ifdef W64_UCRT
    if(load && !uc_reopen(m)) return 0;
#endif
    if(watch){watch->valid=valid && !load && !m->cpu.trap;watch->count=count;}
    return !m->cpu.trap;
}

int w_checkpoint_changes(Machine *m,u8 *buf,int reuse,u8 *changes)
{
    int ok=snapshot(m,buf,0,UINT64_MAX,reuse,0,changes);
    if(m->watch) m->watch->changes=NULL;
    return ok;
}
int w_checkpoint(Machine *m,u8 *buf,int reuse)
{
    return snapshot(m,buf,0,UINT64_MAX,reuse,0,NULL);
}
void w_snapshot(Machine *m,u8 *buf,int load)
{
    if(!snapshot(m,buf,load,UINT64_MAX,0,0,NULL)) m->cpu.trap=1;
    w_forget_pages(m);
}
int w_restore(Machine *m,const u8 *buf,u64 length)
{
    return snapshot(m,(u8 *)buf,1,length,0,0,NULL);
}
int w_restore_v3(Machine *m,const u8 *buf,u32 length)
{
    /* Packed images have no dense v3 checkpoint. Never touch reserved gaps. */
    if(m->p->spans && m->p->spans->length) return 0;
    return snapshot(m,(u8 *)buf,1,length,0,1,NULL);
}
