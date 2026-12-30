#include "fault.h"
#include "inert.h"
#include <windows.h>
#include "image_layout.h"
#ifdef W64_PORT
#include "fault_scope.h"
#endif

void xb_x87_stop(XbCpu *c,const char *why) { (void)c; fprintf(stderr,"%s\n",why); abort(); }
/* Unused legacy 32-bit x87 environment helpers. */
u32 rd16(u32 a){(void)a;abort();}
u32 rd32(u32 a){(void)a;abort();}
void wr16(u32 a,u32 v){(void)a;(void)v;abort();}
void wr32(u32 a,u32 v){(void)a;(void)v;abort();}

u8 *w_try_ptr(Machine *m,u64 a,u64 n,int write)
{
    u64 r=a-m->base;
    if(a>=ARENA64 && a<m->d.brk && n<=m->d.brk-a){
        u64 offset=a-ARENA64;
        if(m->d.restricted && n){
            for(u64 p=offset&~4095ull;p<offset+n;p+=4096)
                if(!w_permits(m,p,write)) return NULL;
        }
        if(write && m->dirty_pages && n){
            u64 first=offset>>12,last=(offset+n-1)>>12;
            for(u64 j=first;j<=last;j++) w_dirty(m->dirty_pages+j);
        }
        return m->ram+offset;
    }
    if(r<m->p->length && n<=m->p->length-r) {
        for(u32 j=0;j<m->p->nsec;j++){
            const WSection *s=m->p->sections+j;
            if(r>=s->start && r<s->end && n<=s->end-r &&
               (s->flags & (write?0x80000000u:0x40000000u))) return m->image+r;
        }
        if(!write && r+n<=4096) return m->image+r;
    }
    return w_space_ptr(m,a,n,write);
}

u8 *w_ptr(Machine *m,u64 a,u64 n,int write)
{
    u8 *p=w_try_ptr(m,a,n,write);
    if(p) return p;
    fprintf(stderr,"W64 memory fault %llx +%llu write=%d at %llx\n",a,n,write,m->cpu.rip);
    w_report(m);
    abort();
}

#ifndef W64_PORT
u8 *w_mapped(X64Cpu *c,u64 a,u32 n,int write){return w_ptr(c->context,a,n,write);}
#endif
_Noreturn void w_observed(void)
{
    fprintf(stderr,"W64 register frames cannot run under a tick\n");
    abort();
}
static void dispatch(X64Cpu *c){w_step(c->context);}

char *w_string(Machine *m,u64 a)
{
    u64 len=0;
    while(GET(a+len,1)) ++len;
    return (char *)R(a,len+1);
}

wchar_t *w_wide(Machine *m,u64 a)
{
    u64 len=0;
    while(GET(a+len,2)) len+=2;
    return (wchar_t *)R(a,len+2);
}


/* The host reserves guest memory at one fixed distance. Pages past the break
   stay uncommitted, and wild guest pointers fault. Host pages are 4 KiB too. */
static int place(Machine *m)
{
    const DWORD watch=MEM_RESERVE|MEM_WRITE_WATCH;
    u64 start=m->base&~65535ull,end=(m->base+m->p->length+65535)&~65535ull;
#ifndef W64_IDENTITY
    /* Find one displacement, but keep the multi-TiB guard gaps outside
       the write-watch bitmap. A racing allocation fails placement safely. */
    void *span=VirtualAlloc(NULL,m->p->space_gib?VSPACE64+((u64)m->p->space_gib<<30):ARENA64+m->capacity,MEM_RESERVE,PAGE_NOACCESS);
    if(!span) return 0;
    m->host=(u64)(uintptr_t)span;
    if(!VirtualFree(span,0,MEM_RELEASE)) return 0;
    if(start) m->space[2]=VirtualAlloc(span,start,MEM_RESERVE,PAGE_NOACCESS);
    if(end<ARENA64)
        m->space[3]=VirtualAlloc((void *)(m->host+end),ARENA64-end,MEM_RESERVE,PAGE_NOACCESS);
    if((start && !m->space[2]) || (end<ARENA64 && !m->space[3])) return 0;
#endif
    m->space[0]=VirtualAlloc((void *)(m->host+start),end-start,watch,PAGE_READWRITE);
    m->space[1]=VirtualAlloc((void *)(m->host+ARENA64),m->capacity,watch,PAGE_READWRITE);
    if(!m->space[0] || !m->space[1] || (u64)m->space[0]!=m->host+start) return 0;
    m->ram=m->space[1];m->image=(u8 *)(m->host+m->base);
    m->committed=HEAP64;
    return VirtualAlloc(m->ram,HEAP64-ARENA64,MEM_COMMIT,PAGE_READWRITE) && w_space_open(m,m->p->space_gib);
}
/* Read-only image pages. The loader and a restore write them while open. */
void w_seal(Machine *m,int open)
{
    ++m->generation;
    if(open || !m->image_access) m->unsealed=1; /* Never trust replacement or unprotected code. */
    DWORD old;
    u32 pages=m->image_access?m->p->length>>12:0;
    for(u32 j=0,k;j<pages;j=k){
        for(k=j+1;k<pages && m->image_access[k]==m->image_access[j];) k++;
        if(m->image_access[j]==1 &&
           !VirtualProtect(m->image+4096ull*j,4096ull*(k-j),open?PAGE_READWRITE:PAGE_READONLY,&old)) abort();
    }
}

static int load(Machine *m,const WProgram *p,const u8 *bytes,FILE *file,u64 base)
{
    if(!p->length || base>ARENA64-p->length || (base!=p->base && !p->nrel)
       || p->nmod>32 || (p->nmod>1 && base!=p->base)) return 0;
    memset(m,0,sizeof *m);
    for(u32 i=0;i<p->nsec;i++)
        if(p->sections[i].start>p->sections[i].end || p->sections[i].end>p->length) return 0;
    m->base=base; m->p=p;
    m->capacity=(u64)(p->arena_mib?p->arena_mib:768)<<20;
    if(m->capacity<16ull<<20 || m->capacity>CAP64) goto invalid;
    m->permissions=calloc(m->capacity>>12,1);
    if(p->eligible || p->pages) m->sites=calloc(W64_SITES,sizeof *m->sites);
    m->dispatch_cache=calloc(1u<<DISPATCH_BITS,sizeof *m->dispatch_cache);
    if(!m->permissions || !place(m)){w_destroy(m);return 0;}
    /* An unaligned relocation base would let a guest page straddle two
       relative pages. Leave these images on the section walker. */
    if(!(base&4095) && p->length>=4096){
        m->image_access=calloc(((u64)p->length+4095)>>12,1);
        if(m->image_access){
            m->image_access[0]=1;
            for(u32 j=0;j<p->nsec;++j){
                const WSection *s=p->sections+j;
                u64 end=s->end<p->length?s->end:p->length;
                for(u64 page=((u64)s->start+4095)>>12;page<(end>>12);++page)
                    m->image_access[page]|=(u8)(s->flags>>30);
            }
        }
    }
    if(!read_image(m,bytes,file)) goto invalid;
    for(u32 j=0;j<p->nrel;j++){
        u64 v;
        u32 at=p->reloc_pages?p->reloc_pages[j/W_RELOC_COUNT][j%W_RELOC_COUNT]:p->relocs[j];
        if(!image_range(p,at,8)) goto invalid;
        memcpy(&v,m->image+at,8); v+=base-p->base; memcpy(m->image+at,&v,8);
    }
    for(const WBinding *b=p->bindings;b && b->slot;b++){
        if(!image_range(p,b->slot,8) || !image_range(p,b->target,1)) goto invalid;
        u64 addr=base+b->target;
        memcpy(m->image+b->slot,&addr,8);
    }
    X64Cpu *c=&m->cpu;
    x64_init(c);
    c->map=w_mapped; c->context=m; c->dispatch=dispatch;
    m->d.brk=HEAP64;
    m->d.scratch=w_alloc(m,W_SCRATCH);
    if(p->late) while(p->late[m->nlate].dll){
        const WDynamic *s=p->late+m->nlate++;
        if(!strcmp(s->name,"D3D12CreateDevice")) m->dx12_service=s->service;
        if(!strcmp(s->name,"D3DCompile") || !strcmp(s->name,"D3D11CreateDevice") ||
           !strcmp(s->name,"D3D11CreateDeviceAndSwapChain") ||
           (!m->dx_service && !strncmp(s->name,"CreateDXGIFactory",17))) m->dx_service=s->service;
    }
    m->hot=calloc(p->count+1ull,sizeof *m->hot);
    if(!m->hot) goto invalid;
    for(u32 j=0;j<p->count;j++){
        const char *name=p->imports[j].name;
        m->hot[j]=w_hot(p->imports+j);
        if(IS("D3D12CreateDevice")) m->dx12_service=p->imports[j].service;
        if(IS("xaudio2_9redist#1")) m->xa_service=p->imports[j].service;
        if(IS("D3DCompile") || IS("D3D11CreateDevice") || IS("D3D11CreateDeviceAndSwapChain") ||
           (!m->dx_service && !strncmp(name,"CreateDXGIFactory",17))) m->dx_service=p->imports[j].service;
        if(IS("ChoosePixelFormat") || IS("SDL_GL_GetProcAddress") || !strncmp(name,"wgl",3)) m->gl_service=p->imports[j].service;
        if(IS("CoCreateInstance")) m->audio_service=p->imports[j].service;
        if(!strcmp(p->imports[j].name,"vkCreateInstance")) m->vk_service=p->imports[j].service;
        u64 v=IMPORT64+8ull*j;
        /* MSVCRT exports variables as addresses, not callable thunks. */
        if(IS("__argc")) v=m->d.scratch;
        if(IS("__argv")) v=m->d.scratch+8;
        if(IS("_acmdln")) v=m->d.scratch+16;
        if(IS("__initenv")) v=m->d.scratch+24;
        if(IS("_fmode")) v=m->d.scratch+40;
        if(IS("__mb_cur_max")){v=m->d.scratch+44;PUT(v,4,4);} /* UTF-8 */
        u32 at=p->imports[j].rva;
        if(!image_range(p,at,8) || !p->imports[j].service) goto invalid;
        memcpy(m->image+at,&v,8);
    }
    c->rsp=STACK64; c->gs_base=STACK64; c->rip=base+p->entry;
    PUT(STACK64+8,8,STACK64); PUT(STACK64+16,8,ARENA64);
    PUT(STACK64+0x30,8,STACK64);
    /* A minimal PEB: image base, heap, Windows 10 version and empty process
       parameters. The CRT reads its flags directly when it exits. */
    u64 peb=w_alloc(m,0x800);
    if(!peb) goto invalid;
    memset(M(peb,0x800),0,0x800);
    PUT(peb+0x10,8,base);PUT(peb+0x20,8,peb+0x400);PUT(peb+0x30,8,1);
    PUT(peb+0x118,4,10);PUT(peb+0x120,2,19045);PUT(peb+0x124,4,2);
    PUT(STACK64+0x60,8,peb);
    if(!w_tls(m,STACK64)) goto invalid;
    m->d.streams=w_alloc(m,FILES64*32);
    m->files[0]=stdin;m->files[1]=stdout;m->files[2]=stderr;
#ifdef W64_PORT
    m->fault_handler=AddVectoredExceptionHandler(1,guest_fault);
    if(!m->fault_handler) goto invalid;
#endif
    w_seal(m,0);
    return 1;
invalid:
    w_destroy(m);return 0;
}

int w_load(Machine *m,const WProgram *p,const u8 *bytes,u64 base)
{
    return load(m,p,bytes,NULL,base);
}

int w_load_file(Machine *m,const WProgram *p,FILE *file,u64 base)
{
    return file && load(m,p,NULL,file,base);
}

void w_destroy(Machine *m)
{
    if(m->live) m->live->close(m);
    for(int i=3;i<FILES64;i++) if(m->files[i]) fclose(m->files[i]);
    if(m->fault_handler) RemoveVectoredExceptionHandler(m->fault_handler);
    if(m->release) m->release(m);
    w_space_close(m);
    free(m->hot);free(m->permissions);
    free(m->sites);free(m->dispatch_cache);free(m->image_access);
    if(m->watch){free(m->watch->list);free(m->watch->pending);free(m->watch->marked);}
    free(m->watch);
    for(int i=0;i<4;i++) if(m->space[i]) VirtualFree(m->space[i],0,MEM_RELEASE);
    memset(m,0,sizeof *m);
}

u64 w_arg(Machine *m,u32 i)
{
    X64Cpu *c=&m->cpu;
    if(i<4) return c->r[i<2?i+1:i+6];
    return GET(c->rsp+8+8ull*i,8);
}

double w_double(Machine *m,u32 i)
{
    u64 v=i<4?m->cpu.ymm[i].q[0]:A(i);
    double result;
    memcpy(&result,&v,8);
    return result;
}

/* Returns the exact number of dispatches spent, at most grant+1. */
static u32 step(Machine *m,u32 grant)
{
    X64Cpu *c=&m->cpu;
    if(!m->working && m->yielded==3) m->yielded=0;
    u64 slot=c->rip-IMPORT64;
    u64 proc=c->rip-PROC64;
    u64 late=c->rip-LATE64;
    if(!(late&7) && late/8<m->nlate){
        const WDynamic *s=m->p->late+late/8;
        u64 pc=c->rip;
        if(m->yielded==3) m->yielded=0;
        c->rax=s->service(m,s->name);
        if(c->rip==pc && m->yielded!=3) c->rip=xpop(c,8);
        return 1;
    }
    Service fn=(c->rip-DX12PROC<0x10000)?m->dx12_service:
               (c->rip-XAPROC<0x10000)?m->xa_service:
               (c->rip-INPUTPROC<0x10000)?m->input_service:
               (proc>=0x30000 && proc<0x40000)?m->dx_service:
               (proc>=0x20000 && proc<0x30000)?m->audio_service:
               (proc>=0x10000 && proc<0x20000)?m->gl_service:NULL;
    if(fn && !(proc&7)){
        c->rax=fn(m,"@dispatch");c->rip=xpop(c,8);return 1;
    }
#ifdef W64_MF
    if(c->rip-MFPROC<0x10000 && !(proc&7)){
        c->rax=w_mf_method(m,(u32)((c->rip-MFPROC)/8));c->rip=xpop(c,8);return 1;
    }
#endif
#ifdef W64_EFFECTS
    if(c->rip-FXPROC<0x10000 && !(proc&7)){
        c->rax=w_effects(m,"@dispatch");c->rip=xpop(c,8);return 1;
    }
#endif
#ifdef W64_DIAGNOSTICS
    if(c->rip-BLOBPROC<40 && !(proc&7)){
        c->rax=w_diagnostics(m,"@dispatch");c->rip=xpop(c,8);return 1;
    }
#endif
    if(c->rip-SECPROC<0x10000 && !(proc&7)){
        c->rax=w_security(m,(u32)((c->rip-SECPROC)/8));c->rip=xpop(c,8);return 1;
    }
    if(c->rip-STREAMPROC<0x10000 && !(proc&7)){
        c->rax=w_stream_method(m,(u32)((c->rip-STREAMPROC)/8));c->rip=xpop(c,8);return 1;
    }
    if(!(proc&7) && proc/8<160 && m->procs[proc/8] && m->vk_service){
        c->rax=m->vk_service(m,m->procs[proc/8]);
        c->rip=xpop(c,8);
        return 1;
    }
    if(!(slot&7) && slot/8<m->p->count){
        const WImport *s=m->p->imports+slot/8;
        u64 pc=c->rip;
        if(m->yielded==3) m->yielded=0;
        m->recent[m->nrecent++%RECENT64]=s->name;
        if(w_import_log) w_log_import(m,s->name);
        c->rax=m->hot[slot/8](m,s->name);
        if(w_import_log) w_log_result(m,s->name);
        /* SDL_RunApp tail-enters guest main. A blocked worker retries the import. */
        if(c->rip==pc && m->yielded!=3) c->rip=xpop(c,8);
        return 1;
    }
    u64 pc=c->rip-m->base+m->p->base;
    /* Cache hot translated blocks. Check the full PC on every hit so
       collisions and rebased modules still use the sorted table. */
    const WEntry *hit=m->dispatch_cache?w_cached(m,pc):NULL;
    if(!hit || !hit->run || hit->pc!=pc){
        hit=w_lookup_code(m->p,pc,0);
        if(!hit){
#ifdef W64_PORT
            w_deliver(m,EXCEPTION_ACCESS_VIOLATION,c->rip,8);return 1;
#else
            fprintf(stderr,"unmapped guest RIP %llx\n",c->rip);
            w_report(m);abort();
#endif
        }
        if(m->dispatch_cache) *w_cached(m,pc)=*hit;
    }
    /* Parts name each other at the linked base. A pending event ends the grant. */
    if(m->base!=m->p->base || m->stopped || m->posted || m->yielded ||
       c->tick || c->map!=w_mapped || m->unsealed) grant=0;
    m->left=grant;
#ifdef W64_PORT
    run_scoped(m,hit->run);
#else
    hit->run(c);
#endif
    grant-=m->left;
    m->left=0;
    return grant+1;
}

X64Fn *w64_resolve(Machine *m,W64FastIC *slot,u64 site,u64 target)
{
    const WProgram *p=m->p;
    if(!m->image_access || m->unsealed || m->base!=p->base || target-m->base>=p->length ||
       m->image_access[(target-m->base)>>12]!=1) return NULL;
    const WEntry *hit=w_lookup_code(p,target,1);
    if(!hit) return NULL;
    slot->site=site;slot->target=target;slot->generation=m->generation;
    return slot->part=hit->run;
}

void w_step(Machine *m){step(m,0);}

/* Preserve the exact number of dispatches charged to the scheduler. Fuel is
   what remains for inlined leaves and for chained parts. A relocated image
   keeps literal guest addresses unlinked and returns here every time. */
u32 w_advance(Machine *m,u32 budget)
{
    return budget?step(m,budget-1):0;
}

u64 w_call(Machine *m,u64 fn,u64 a,u64 b,u64 d,u64 e)
{
    X64Cpu saved=m->cpu,*c=&m->cpu;
    ++m->callbacks;
    c->rsp=(c->rsp&~15ull)-32;
    xpush(c,0,8);
    c->rcx=a;c->rdx=b;c->r8=d;c->r9=e;c->rip=fn;
    while(c->rip && !m->stopped && !c->trap){
        if(m->live) m->live->run(m,1u<<16);else w_advance(m,1u<<16);
    }
    if(c->trap) abort();
    u64 v=c->rax,tsc=c->tsc,rng=c->rng;
    *c=saved;c->tsc=tsc;c->rng=rng;
    --m->callbacks;
    return v;
}

void w_boot(Machine *m)
{
#ifdef W64_PORT
    w_stack_init(m,STACK64,ARENA64+65536);
#endif
    w_notify(m,1);
    m->cpu.rsp-=32;
    xpush(&m->cpu,0,8);
}

void w_event(Machine *m,u32 code,int down)
{
    Device *d=&m->d;
    if(d->last-d->first<64) d->queue[d->last++%64]=code|(down?0x10000u:0);
}
