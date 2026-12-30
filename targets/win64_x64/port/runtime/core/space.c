/* Host pages carry the guest's protection, so translated code needs no check
   of its own. Nothing here is executable: a guest execute bit never grants
   host execution. The page states serve queries and host services. */
#include "space.h"
#include <windows.h>

enum { UNIT=65536 };

static u64 fail(Machine *m,u32 code){PUT(m->d.scratch+48,4,code);return 0;}

/* The host protection for a guest one, or 0 for a value nobody supports. */
static DWORD host_flags(u32 prot)
{
    switch(prot){
    case PAGE_NOACCESS:case PAGE_EXECUTE:return PAGE_NOACCESS;
    case PAGE_READONLY:case PAGE_EXECUTE_READ:return PAGE_READONLY;
    case PAGE_READWRITE:case PAGE_EXECUTE_READWRITE:return PAGE_READWRITE;
    default:return 0;
    }
}
static int allows(u8 p,int write)
{
    return p==PAGE_READWRITE || p==PAGE_EXECUTE_READWRITE ||
        (!write && (p==PAGE_READONLY || p==PAGE_EXECUTE_READ));
}
static int committed(u8 p){return p && p!=PAGE_RESERVED64;}

/* The guest reserves from the first four fifths. w_space_map has the rest. */
static u64 own(const VSpace *v){return v->size/5*4;}

int w_space_open(Machine *m,u32 gib)
{
    if(!gib) return 1;
    VSpace *v=calloc(1,sizeof *v);
    if(!v) return 0;
    m->vspace=v;v->size=((u64)gib<<30)/4*5;
    v->ram=VirtualAlloc((void *)(m->host+VSPACE64),own(v),MEM_RESERVE|MEM_WRITE_WATCH,PAGE_READWRITE);
    v->page=VirtualAlloc(NULL,v->size>>12,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    v->exposed=calloc(v->size>>20,1);
    return v->ram && v->page && v->exposed;
}
void w_space_close(Machine *m)
{
    VSpace *v=m->vspace;
    if(!v) return;
    for(u32 j=0;j<v->count;j++) if(v->list[j].shared) VirtualFree(v->ram+(v->list[j].base-VSPACE64),0,MEM_RELEASE);
    if(v->ram) VirtualFree(v->ram,0,MEM_RELEASE);
    if(v->page) VirtualFree(v->page,0,MEM_RELEASE);
    free(v->exposed);free(v->runs);free(v);m->vspace=NULL;
}
int w_space_holds(const Machine *m,u64 a)
{
    return m->vspace && a-VSPACE64<m->vspace->size;
}
u64 w_space_size(const Machine *m){return own(m->vspace);}
u64 w_space_committed(const Machine *m){return m->vspace?m->vspace->committed:0;}

u8 *w_space_ptr(Machine *m,u64 a,u64 n,int write)
{
    VSpace *v=m->vspace;
    u64 off=a-VSPACE64;
    if(!v || off>=v->size || n>v->size-off) return NULL;
    for(u64 p=off>>12,last=(off+(n?n-1:0))>>12;p<=last;p++)
        if(!allows(v->page[p],write)) return NULL;
    /* Register frames and host services reach private far memory here.
       Retain exposure even for read pointers and across capture, since a
       caller can keep a mapped pointer. Only write-watch decides dirtiness. */
    u64 first=off>>20,last=(off+(n?n-1:0))>>20;
    for(u64 j=first;j<=last;j++) w_dirty(v->exposed+j);
    return v->ram+off;
}
u64 w_space_end(Machine *m,u64 a)
{
    VSpace *v=m->vspace;
    if(!w_space_holds(m,a)) return 0;
    u64 p=(a-VSPACE64)>>12,first=p;
    while(p<v->size>>12 && allows(v->page[p],0)) p++;
    return p==first?0:VSPACE64+(p<<12);
}

/* First region that ends after an address. */
static u32 after(const VSpace *v,u64 a)
{
    u32 lo=0,hi=v->count;
    while(lo<hi){
        u32 j=lo+(hi-lo)/2;
        if(v->list[j].base+v->list[j].size<=a) lo=j+1; else hi=j;
    }
    return lo;
}
static SpaceRegion *region(VSpace *v,u64 a)
{
    u32 j=after(v,a);
    return j<v->count && v->list[j].base<=a?v->list+j:NULL;
}

/* Pages of one state from here on. Reserved runs can be millions of pages. */
static u64 run(const u8 *p,u64 count)
{
    u64 n=1,word;
    while(n<count && p[n]==*p && ((uintptr_t)(p+n)&7)) n++;
    if(n<count && p[n]==*p){
        const u64 same=*p*0x0101010101010101ull;
        while(n+8<=count && (memcpy(&word,p+n,8),word==same)) n+=8;
    }
    while(n<count && p[n]==*p) n++;
    return n;
}

u64 w_space_query(Machine *m,u64 a,u64 dest,u64 len)
{
    VSpace *v=m->vspace;
    if(!dest || len<sizeof(MEMORY_BASIC_INFORMATION)) return fail(m,ERROR_BAD_LENGTH);
    MEMORY_BASIC_INFORMATION x={0};
    u64 page=a&~4095ull;
    u32 j=after(v,a);
    x.BaseAddress=(void *)page;
    if(j<v->count && v->list[j].base<=a){
        const SpaceRegion *r=v->list+j;
        const u8 *p=v->page+((page-VSPACE64)>>12);
        x.AllocationBase=(void *)r->base;x.AllocationProtect=r->initial;x.Type=MEM_PRIVATE;
        x.State=committed(*p)?MEM_COMMIT:MEM_RESERVE;
        x.Protect=committed(*p)?*p:0;
        x.RegionSize=run(p,(r->base+r->size-page)>>12)<<12;
    }else{
        x.State=MEM_FREE;x.Protect=PAGE_NOACCESS;
        x.RegionSize=(j<v->count?v->list[j].base:VSPACE64+v->size)-page;
    }
    memcpy(M(dest,sizeof x),&x,sizeof x);
    return sizeof x;
}

/* Also valid over pages that are already committed, which keep their bytes. */
static u64 commit(Machine *m,u64 start,u64 size,u32 prot)
{
    VSpace *v=m->vspace;
    u8 *p=v->page+((start-VSPACE64)>>12);
    if(!VirtualAlloc(v->ram+(start-VSPACE64),size,MEM_COMMIT,host_flags(prot))) return fail(m,ERROR_COMMITMENT_LIMIT);
    for(u64 j=0;j<size>>12;j++) v->committed+=committed(p[j])?0:4096;
    v->mapped=0;memset(p,(int)prot,size>>12);
    return start;
}
static int decommit(Machine *m,u64 start,u64 size,u8 state)
{
    VSpace *v=m->vspace;
    u8 *p=v->page+((start-VSPACE64)>>12);
    v->mapped=0;
    for(u64 j=0,n;j<size>>12;j+=n){
        n=run(p+j,(size>>12)-j);
        if(!committed(p[j])) continue;
        if(!VirtualFree(v->ram+(start-VSPACE64)+(j<<12),n<<12,MEM_DECOMMIT)) return 0;
        v->committed-=n<<12;
    }
    memset(p,state,size>>12);
    return 1;
}

static void insert(VSpace *v,u32 j,SpaceRegion r)
{
    memmove(v->list+j+1,v->list+j,(v->count-j)*sizeof *v->list);
    v->mapped=0;v->list[j]=r;v->count++;
}
static void drop(VSpace *v,SpaceRegion *r)
{
    u32 j=(u32)(r-v->list);
    v->mapped=0;v->count--;
    memmove(r,r+1,(v->count-j)*sizeof *r);
}
static u64 reserve(Machine *m,u64 a,u64 n,u32 prot,int now)
{
    VSpace *v=m->vspace;
    u64 base=a?a&~(u64)(UNIT-1):VSPACE64,size=((a?a-base:0)+n+4095)&~4095ull;
    u32 j=after(v,base);
    if(v->count==SPACE_REGIONS) return fail(m,8);
    if(a){
        if(j<v->count && v->list[j].base<base+size) return fail(m,487);
    }else for(;j<v->count && v->list[j].base<base+size;j++)
        base=(v->list[j].base+v->list[j].size+UNIT-1)&~(u64)(UNIT-1);
    if(size>own(v) || base-VSPACE64>own(v)-size) return fail(m,a?487:8);
    if(now && !commit(m,base,size,prot)) return 0;
    if(!now) memset(v->page+((base-VSPACE64)>>12),PAGE_RESERVED64,size>>12);
    insert(v,j,(SpaceRegion){base,size,prot,0});
    return base;
}

static u64 allocate(Machine *m,u64 a,u64 n,u32 flags,u32 prot)
{
    const u32 known=MEM_COMMIT|MEM_RESERVE|MEM_TOP_DOWN|MEM_WRITE_WATCH;
    if(!host_flags(prot) || !n || n>own(m->vspace) || (flags&~known) ||
       !(flags&(MEM_COMMIT|MEM_RESERVE)) || (flags&MEM_WRITE_WATCH)) return fail(m,87);
    if(!a || (flags&MEM_RESERVE)) return reserve(m,a,n,prot,(flags&MEM_COMMIT)!=0);
    u64 start=a&~4095ull,size=(a+n+4095-start)&~4095ull;
    SpaceRegion *r=region(m->vspace,a);
    if(!r || start+size>r->base+r->size) return fail(m,487);
    return commit(m,start,size,prot);
}

u64 w_space_map(Machine *m,u64 n)
{
    VSpace *v=m->vspace;
    if(!v || !n || v->count==SPACE_REGIONS || n>v->size/5) return 0;
    u64 base=VSPACE64+own(v),size=(n+UNIT-1)&~(u64)(UNIT-1);
    u32 j=after(v,base);
    for(;j<v->count && v->list[j].base<base+size;j++) base=v->list[j].base+v->list[j].size;
    if(base-VSPACE64>v->size-size) return 0;
    u8 *p=v->ram+(base-VSPACE64);
    if(!VirtualAlloc(p,size,MEM_RESERVE|MEM_COMMIT|MEM_WRITE_WATCH,PAGE_READWRITE)) return 0;
    memset(v->page+((base-VSPACE64)>>12),PAGE_READWRITE,size>>12);
    v->committed+=size;
    insert(v,j,(SpaceRegion){base,size,PAGE_READWRITE,1});
    return base;
}
void w_space_unmap(Machine *m,u64 a)
{
    VSpace *v=m->vspace;
    SpaceRegion *r=w_space_holds(m,a)?region(v,a):NULL;
    if(!r || !r->shared || r->base!=a) return;
    VirtualFree(v->ram+(a-VSPACE64),0,MEM_RELEASE);
    memset(v->page+((a-VSPACE64)>>12),0,r->size>>12);
    v->committed-=r->size;
    drop(v,r);
}

u64 w_space_call(Machine *m,const char *name)
{
    VSpace *v=m->vspace;
    u64 a=A(0),n=A(1);
    u32 flags=U(2);
    if(IS("VirtualAlloc")) return allocate(m,a,n,flags,U(3));
    if(n>v->size) return fail(m,87);
    SpaceRegion *r=region(v,a);
    u64 start=a&~4095ull,size=(a+n+4095-start)&~4095ull;
    if(!r || r->shared || start+size>r->base+r->size) return fail(m,487);
    u8 *p=v->page+((start-VSPACE64)>>12);
    if(IS("VirtualProtect")){
        DWORD host=host_flags(flags),old;
        if(!host || !A(3) || !n) return fail(m,87);
        for(u64 j=0;j<size>>12;j++) if(!committed(p[j])) return fail(m,487);
        if(!VirtualProtect(v->ram+(start-VSPACE64),size,host,&old)) return fail(m,487);
        PUT(A(3),4,*p);
        v->mapped=0;memset(p,(int)flags,size>>12);
        return 1;
    }
    if(flags==MEM_RELEASE){
        if(n || a!=r->base) return fail(m,87);
        if(!decommit(m,r->base,r->size,0)) return fail(m,487);
        drop(v,r);
        return 1;
    }
    if(flags!=MEM_DECOMMIT || (!n && a!=r->base)) return fail(m,87);
    return decommit(m,start,n?size:r->size,PAGE_RESERVED64)?1:fail(m,487);
}

#include "space_snapshot.h"
