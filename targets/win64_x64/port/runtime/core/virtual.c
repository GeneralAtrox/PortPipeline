/* Page state belongs to the guest snapshot. Image protections always come
   from the PE section table. A guest execute bit never grants host execution. */
#include "space.h"
#include <windows.h>

/* The checkpoint format has one byte per page. Bit 7 is unused by the
   accepted base protections. Stack reserves are backed by the arena and
   stay in the snapshot so retiring a worker cannot change its length. */
enum { GUARD=128, STACK_RESERVE=PAGE_STACK_RESERVE64 };
static u32 decode(u8 p){return (p&127u)|((p&GUARD)?PAGE_GUARD:0);}
static int valid(u32 flags)
{
    if(flags&PAGE_GUARD){
        flags&=~(u32)PAGE_GUARD;
        if(flags==PAGE_NOACCESS) return 0;
    }
    return flags==PAGE_NOACCESS || flags==PAGE_READONLY || flags==PAGE_READWRITE ||
        flags==PAGE_EXECUTE || flags==PAGE_EXECUTE_READ || flags==PAGE_EXECUTE_READWRITE;
}
static u64 failure(Machine *m,u32 code){PUT(m->d.scratch+48,4,code);return 0;}
static Region *find_region(Device *d,u64 a)
{
    for(u32 i=0;i<512;i++){
        Region *r=d->regions+i;
        if(a-r->base<r->size) return r;
    }
    return NULL;
}
static void protect(Machine *m,u64 base,u64 size,u32 prot)
{
    Device *d=&m->d;
    if(prot&PAGE_GUARD) prot=(prot&127u)|GUARD;
    u8 *p=m->permissions+((base-ARENA64)>>12);
    for(u64 j=0;j<(size>>12);j++){
        if(p[j] && p[j]!=PAGE_READWRITE) d->restricted--;
        if(prot && prot!=PAGE_READWRITE) d->restricted++;
        p[j]=(u8)prot;
    }
}
void w_stack_init(Machine *m,u64 teb,u64 low)
{
    u64 limit=teb-65536;
    PUT(teb+16,8,limit);PUT(teb+0x1478,8,low);
    if(!VirtualFree(m->ram+(low-ARENA64),limit-low-4096,MEM_DECOMMIT)) abort();
    w_forget_pages(m);
    protect(m,low,limit-low-4096,STACK_RESERVE);
    protect(m,limit-4096,4096,PAGE_READWRITE|PAGE_GUARD);
}
static u64 stack_low(u64 teb)
{
    return teb==STACK64?ARENA64+65536:teb-0x100000;
}
void w_stack_release(Machine *m,u64 teb)
{
    u64 low=stack_low(teb);
    /* The heap free list may reuse this entire block. */
    if(!VirtualAlloc(m->ram+(low-ARENA64),teb-low,MEM_COMMIT,PAGE_READWRITE)) abort();
    protect(m,low,teb-low,0);
}
static u64 stack_at(Machine *m,u64 page)
{
    for(int j=0;j<=WORKERS64;j++){
        Worker *job=j?m->d.jobs+j-1:NULL;
        if(job && !job->handle) continue;
        u64 teb=job?job->teb:STACK64;
        if(page>=teb) continue;
        u64 low=stack_low(teb);
        if(page>=low && GET(teb+0x1478,8)==low) return teb;
    }
    return 0;
}

/* Called only for translated accesses, never by a probing host API. */
u32 w_page_fault(Machine *m,u64 a,u32 n,int wr,u64 *bad)
{
    *bad=a;
    if(a<ARENA64 || a>=m->d.brk || n>m->d.brk-a) return EXCEPTION_ACCESS_VIOLATION;
    for(u64 page=a&~4095ull;page<a+n;page+=4096){
        u64 off=page-ARENA64;
        if(w_permits(m,off,wr)) continue;
        *bad=page>a?page:a;
        u8 p=m->permissions[off>>12];
        if(p>=STACK_RESERVE || !(p&GUARD)) return EXCEPTION_ACCESS_VIOLATION;
        protect(m,page,4096,p&127u);
        u64 teb=stack_at(m,page);
        if(!teb || GET(teb+16,8)!=page+4096) return EXCEPTION_GUARD_PAGE;
        PUT(teb+16,8,page);
        if(page==stack_low(teb)) return EXCEPTION_STACK_OVERFLOW;
        if(!VirtualAlloc(m->ram+off-4096,4096,MEM_COMMIT,PAGE_READWRITE)) return EXCEPTION_STACK_OVERFLOW;
        protect(m,page-4096,4096,PAGE_READWRITE|PAGE_GUARD);
    }
    return 0;
}

/* A writable section starts as PAGE_READWRITE. Recent CRTs hold their function
   table read-only between updates, and check the old value they get back.
   Track that state for the guest. A write to such a page is not trapped.
   Other sections stay sealed, because snapshots do not carry their bytes. */
static ImagePage *image_page(Machine *m,u32 page)
{
    for(u32 i=0;i<16;i++) if(m->d.image_pages[i].page==page) return m->d.image_pages+i;
    return NULL;
}
static int writable_page(Machine *m,u64 page)
{
    for(u32 i=0;i<m->p->nsec;i++){
        const WSection *s=m->p->sections+i;
        if((s->flags&IMAGE_SCN_MEM_WRITE) && page+4096>s->start && page<s->end) return 1;
    }
    return 0;
}
static u64 protect_image(Machine *m,u64 start,u64 size,u32 prot,u64 out)
{
    if(!valid(prot) || !out || !size) return failure(m,87);
    if(prot!=PAGE_READONLY && prot!=PAGE_READWRITE) return failure(m,487);
    u32 first=(u32)((start-m->base)>>12)+1,count=(u32)(size>>12),needed=0,spare=0;
    for(u32 i=0;i<count;i++){
        if(!writable_page(m,(u64)(first+i-1)<<12)) return failure(m,487);
        needed+=!image_page(m,first+i);
    }
    for(u32 i=0;i<16;i++) spare+=!m->d.image_pages[i].page;
    if(prot==PAGE_READONLY && needed>spare) return failure(m,8);
    ImagePage *entry=image_page(m,first);
    PUT(out,4,entry?entry->prot:PAGE_READWRITE);
    for(u32 i=0;i<count;i++){
        entry=image_page(m,first+i);
        if(prot==PAGE_READONLY){
            if(!entry) entry=image_page(m,0);
            if(entry){entry->page=first+i;entry->prot=prot;}
        }else if(entry) memset(entry,0,sizeof *entry);
    }
    return 1;
}
static u64 query(Machine *m,u64 a,u64 dest,u64 len)
{
    if(w_space_holds(m,a)) return w_space_query(m,a,dest,len);
    if(!dest || len<48) return failure(m,ERROR_BAD_LENGTH);
    if(!w_try_ptr(m,dest,48,1)) return failure(m,ERROR_NOACCESS);
    MEMORY_BASIC_INFORMATION x={0};
    Device *d=&m->d;
    u64 page=a&~4095ull;
    x.BaseAddress=(void *)page;
    x.State=MEM_COMMIT;x.Type=MEM_PRIVATE;
    if(a-m->base<m->p->length){
        const WModule *mod=w_image(m,a);
        u64 end=m->base+m->p->length;
        x.AllocationBase=(void *)(m->base+(mod?mod->offset:0));
        x.Type=MEM_IMAGE;x.AllocationProtect=PAGE_EXECUTE_WRITECOPY;x.Protect=PAGE_READONLY;
        for(u32 i=0;i<m->p->nsec;i++){
            const WSection *s=m->p->sections+i;
            if(a-m->base>=s->end) continue;
            if(a-m->base<s->start){end=m->base+s->start;break;}
            x.Protect=s->flags&IMAGE_SCN_MEM_WRITE?PAGE_READWRITE:
                s->flags&IMAGE_SCN_MEM_EXECUTE?PAGE_EXECUTE_READ:PAGE_READONLY;
            end=m->base+s->end;break;
        }
        /* AllocationBase identifies the image. BaseAddress and RegionSize
           describe only the contiguous run starting at the requested page. */
        if(mod && end>m->base+mod->offset+mod->length) end=m->base+mod->offset+mod->length;
        x.RegionSize=(end-page+4095)&~4095ull;
    }else if(a>=ARENA64 && a<d->brk){
        u64 teb=stack_at(m,page);
        for(u32 i=0;i<128;i++){
            const FileView *v=d->views+i;
            if(!v->base || page-v->base>=v->size) continue;
            x.AllocationBase=(void *)v->base;
            x.RegionSize=(v->base+v->size-page+4095)&~4095ull;
            x.Type=MEM_MAPPED;
            x.AllocationProtect=x.Protect=v->raw?PAGE_WRITECOPY:v->write?PAGE_READWRITE:PAGE_READONLY;
            memcpy(M(dest,sizeof x),&x,sizeof x);return sizeof x;
        }
        Region *r=find_region(d,a);
        u64 end=r?r->base+r->size:(d->brk+4095)&~4095ull;
        x.AllocationBase=(void *)(r?r->base:ARENA64);
        x.AllocationProtect=r?r->initial:PAGE_READWRITE;
        if(teb){end=teb;x.AllocationBase=(void *)stack_low(teb);}
        u8 *p=m->permissions+((page-ARENA64)>>12);
        x.Protect=*p?decode(*p):PAGE_READWRITE;
        if(*p==PAGE_RESERVED64 || *p==STACK_RESERVE){x.State=MEM_RESERVE;x.Protect=0;}
        if(*p==PAGE_FREE64){x.State=MEM_FREE;x.Type=x.Protect=x.AllocationProtect=0;x.AllocationBase=NULL;}
        x.RegionSize=4096;
        while(page+x.RegionSize<end && p[x.RegionSize>>12]==*p) x.RegionSize+=4096;
    }else{
        if(page>=ARENA64+m->capacity) return failure(m,ERROR_INVALID_PARAMETER);
        u64 end=page<m->base?m->base:page<ARENA64?ARENA64:ARENA64+m->capacity;
        x.State=MEM_FREE;x.Type=0;x.RegionSize=end-page;
    }
    memcpy(M(dest,sizeof x),&x,sizeof x);return sizeof x;
}
u64 w_virtual(Machine *m,const char *name)
{
    Device *d=&m->d;
    u64 a=A(0),n=A(1),start=a&~4095ull;
    u32 flags=U(2);
#ifdef W64_PROCESS_INFO
    if(IS("VirtualQueryEx")) return a==BAD64?query(m,n,A(2),A(3)):failure(m,6);
#endif
    if(IS("VirtualQuery")) return query(m,a,n,A(2));
    if(w_space_holds(m,a) || (m->vspace && !a && IS("VirtualAlloc"))) return w_space_call(m,name);
    if(n>m->capacity || a>ARENA64+m->capacity) return failure(m,87);
    u64 size=(a+n+4095-start)&~4095ull;
    if(IS("VirtualProtect") && a-m->base<m->p->length) return protect_image(m,start,size,flags,A(3));
    Region *r=find_region(d,a);
    if(IS("VirtualAlloc")){
        u32 prot=U(3);
        /* MEM_RESET permits retention of all bytes. A deterministic guest
           keeps them and preserves both protection and commitment. */
        if(flags==MEM_RESET){
            if(!n || !valid(prot)) return failure(m,87);
            if(!r || start+size>r->base+r->size) return failure(m,487);
            for(u64 page=start;page<start+size;page+=4096)
                if(m->permissions[(page-ARENA64)>>12]==PAGE_RESERVED64) return failure(m,487);
            return start;
        }
        if(!valid(prot) || !n || !(flags&(MEM_COMMIT|MEM_RESERVE)) ||
           (flags&~(MEM_COMMIT|MEM_RESERVE|MEM_TOP_DOWN))) return failure(m,87);
        if(!a || (flags&MEM_RESERVE)){
            if(r) return failure(m,487);
            for(u32 i=0;i<512;i++) if(!d->regions[i].base){r=d->regions+i;break;}
            if(!r) return failure(m,8);
            u64 base=a?a&~65535ull:(d->brk+65535)&~65535ull;
            if(a) size+=start-base;
            /* Reuse released holes without routing reservations through the
               zero-filling heap free list. Only guest commits need host pages. */
            if(!a && d->restricted){
                u64 run=0;
                for(u64 page=HEAP64;page+4096<=d->brk;page+=4096){
                    if(m->permissions[(page-ARENA64)>>12]!=PAGE_FREE64) run=0;
                    else if(!run && !(page&65535)) run=page;
                    if(run && page+4096-run>=size){base=run;break;}
                }
            }
            if(base<HEAP64 || base+size>ARENA64+m->capacity) return failure(m,a?487:8);
            for(u64 page=base;page<base+size && page<d->brk;page+=4096)
                if(m->permissions[(page-ARENA64)>>12]!=PAGE_FREE64) return failure(m,487);
            if((flags&MEM_COMMIT) &&
               !VirtualAlloc(m->ram+(base-ARENA64),size,MEM_COMMIT,PAGE_READWRITE)) return failure(m,8);
            u64 first=(d->brk+4095)&~4095ull;
            if(base>first) protect(m,first,base-first,PAGE_FREE64);
            if(base+size>d->brk) d->brk=base+size;
            r->base=base;r->size=size;r->initial=prot;
            protect(m,base,size,flags&MEM_COMMIT?prot:PAGE_RESERVED64);
            return base;
        }
        if(!r || start+size>r->base+r->size) return failure(m,487);
        if(!VirtualAlloc(m->ram+(start-ARENA64),size,MEM_COMMIT,PAGE_READWRITE)) return failure(m,8);
        for(u64 page=start;page<start+size;page+=4096)
            if(m->permissions[(page-ARENA64)>>12]==PAGE_RESERVED64) protect(m,page,4096,prot);
        return start;
    }
    if(!r || start+size>r->base+r->size) return failure(m,487);
    if(IS("VirtualProtect")){
        if(!valid(flags) || !A(3) || !n) return failure(m,87);
        if(!w_try_ptr(m,A(3),4,1)) return failure(m,ERROR_NOACCESS);
        for(u64 page=start;page<start+size;page+=4096)
            if(m->permissions[(page-ARENA64)>>12]==PAGE_RESERVED64) return failure(m,487);
        PUT(A(3),4,decode(m->permissions[(start-ARENA64)>>12]));
        protect(m,start,size,flags);return 1;
    }
    if(flags==MEM_RELEASE && !n && a==r->base){
        if(!VirtualFree(m->ram+(a-ARENA64),r->size,MEM_DECOMMIT)) return failure(m,487);
        ++m->generation;w_forget_pages(m);
        protect(m,a,r->size,PAGE_FREE64);
        memset(r,0,sizeof *r);
        while(d->brk>HEAP64 && m->permissions[((d->brk-ARENA64)-1)>>12]==PAGE_FREE64){
            d->brk-=4096;
            protect(m,d->brk,4096,0);
        }
        if(m->committed>d->brk) m->committed=(d->brk+4095)&~4095ull;
        return 1;
    }
    if(flags!=MEM_DECOMMIT || (!n && a!=r->base)) return failure(m,87);
    if(!n) size=r->size;
    if(!VirtualFree(m->ram+(start-ARENA64),size,MEM_DECOMMIT)) return failure(m,487);
    ++m->generation;w_forget_pages(m);
    protect(m,start,size,PAGE_RESERVED64);
    return 1;
}
