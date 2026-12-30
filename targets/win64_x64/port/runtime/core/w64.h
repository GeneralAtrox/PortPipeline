#ifndef W64_H
#define W64_H
#define X64_SCALAR_MAP w_scalar
#define X64_VIEW_PTR w_view
#define X64_STACK_PTR(v,a,n,wr) w_marked(v,a,n,wr)
#if defined(W64_GL) || defined(W64_ICD)
/* One unconditional mark at the first byte. A reader also checks the page below. */
#define W64_MARK(v,a) w_dirty((v)->dirty+(((a)>>12)&(DIRTY64-1)))
#else
#define W64_MARK(v,a) ((void)0)
#endif
#define DIRTY64 (1u<<20) /* pages in CAP64 */
#define w_view(v,a,n,wr) w_marked(v,a,n,wr)
struct X64View;
static __forceinline unsigned char *w_marked(const struct X64View *,unsigned long long,unsigned,int);
#include "x64_cpu.h"
#include <stdio.h>
#include <stddef.h>
#define ARENA64 0x40000000000ull
#define IMPORT64 0x70000000000ull
#define STACK64 (ARENA64+0x400000)
#define HEAP64 (STACK64+0x20000)
#define CAP64 (4ull<<30)
#define BINS64 160
#define WORKERS64 48
#define FILES64 256
#define VSPACE64 0x48000000000ull /* Optional reservations, see space.h. */
#define RECENT64 24
#define PAGE_RESERVED64 255
#define PAGE_FREE64 254
#define PROC64 (IMPORT64+0x10000000)
#define VKLIB64 (IMPORT64+0x20000000)
typedef struct Machine Machine;
typedef struct VSpace VSpace;
typedef u64 (*Service)(Machine *,const char *);
typedef struct WEntry { u64 pc; X64Fn *run; } WEntry;
#define DX12PROC (PROC64+0x50000)
#define XAPROC (PROC64+0x60000)
#define INPUTPROC (PROC64+0x70000)
#define SECPROC (PROC64+0x90000)
#define STREAMPROC (PROC64+0x80000)
#define LATE64 (PROC64+0x40000)
#define LIB64 (VKLIB64+0x10000)
typedef struct WDynamic { const char *dll,*name; Service service; } WDynamic;
typedef struct WImport { u32 rva; const char *name; Service service; } WImport;
typedef struct WSection { u32 start,end,flags; } WSection;
typedef struct WExport { const char *name; u32 ordinal; u64 rva; } WExport;
typedef struct WBinding { u32 slot,target; } WBinding;
typedef struct WModule {
    const char *name;
    u32 offset,length,entry,pdata,nfunc,tls,raw,zeros,index;
    const u32 *callbacks;
    const WExport *exports;
    const u32 *fh;
    u32 nfh;
} WModule;
typedef struct WSpan { u32 start,length; } WSpan;
enum { W_ENTRY_COUNT=32768, W_RELOC_COUNT=65536 };
typedef struct WPage { const WEntry *code; const u8 *eligible; } WPage;
typedef struct WProgram {
    const char *identity;
    u64 base;
    u32 length,entry;
    const WEntry *code; u32 ncode;
    const WImport *imports; u32 count;
    const u32 *relocs; u32 nrel;
    const WSection *sections; u32 nsec;
    const WModule *modules; u32 nmod;
    const WBinding *bindings;
    const WDynamic *late;
    u32 arena_mib;
    const u8 *eligible; /* One byte per code entry, immutable non-EH roots. */
    const WSpan *spans; /* Ordered packed image runs, zero-length terminator. */
    const WPage *pages; const u32 *const *reloc_pages;
    u32 space_gib;
} WProgram;
extern const WProgram program;
typedef struct Voice { u64 samples; u32 length,cursor,left,right; } Voice;
typedef struct Worker {
    u64 handle, wake, condition, deadline;
    u32 generation,suspended,error,attached;
    u64 teb,description,work;
    s32 priority;
    u32 affinity,ideal;
    u8 regs[offsetof(X64Cpu,context)];
} Worker;
typedef struct Waiter { u64 key,until; u32 signaled,timed; } Waiter;
typedef struct Region { u64 raw,base,size; u32 initial; } Region;
typedef struct ImagePage { u32 page,prot; } ImagePage; /* Relative page+1, or 0 when free. */
typedef struct SectionMap { u64 handle,raw,base,size; u32 open,file,refs,write; } SectionMap;
typedef struct FileView { u64 base,raw,size; u32 index,write; } FileView;
typedef struct Message { u64 w,l; u32 msg,ms; } Message;
typedef struct GuestWindow {
    u64 hwnd,proc,user,title;
    u32 style,exstyle,x,y,width,height,invalid,painting;
} GuestWindow;
typedef struct Property {u64 hwnd,key,value;} Property;
typedef struct Device {
    u64 brk,top,bins[BINS64],argv,cmd,wcmd,wargv,env,streams,locale,scratch;
    u64 surface,screen,target,callback,user,pcm,effect,effect_user;
    u32 argc,ms,frames,rate,color,ww,wh,buttons,random,events,flags;
    s32 dx,dy;
    u32 queue[64],first,last,refresh; /* Guest refresh deadline in former padding. */
    Message messages[128];
    u8 packets[256][48],keys[256];
    u32 pending,serial,raw_mask,no_legacy;
    u64 wndproc;
    GuestWindow windows[16];
    Property props[128];
    u8 window_class[80];
    u64 class_name;
    Voice voice[64];
    Worker jobs[WORKERS64];
    Waiter waits[WORKERS64+1];
    u64 fls_mask,destructors[64],main_description;
    s32 main_priority;
    u32 entropy,restricted;
    Region regions[512];
    ImagePage image_pages[16];
    u64 peak_commit;
    u64 filepos[FILES64],port[FILES64],completion_key[FILES64];
    wchar_t paths[FILES64][260];
    u8 open[FILES64],overlapped[FILES64]; /* 1 save, 2 asset, +2 for a directory. */
    u64 ports[16],timers[32];
    u32 affinity,main_affinity,main_ideal;
    u32 rumble[4],pad_disabled;
    u8 scans[256];
    u8 pins[FILES64],closed[FILES64],writable[FILES64];
    SectionMap maps[64];
    FileView views[128];
    u64 window,mode,fullscreen,filter,filter_arg,stream,video_flags,extensions;
    u64 vk,framebuffer,counter,tls_mask,draws;
    u64 gl,endpoint,veh,net,security;
    u32 slices;
    u32 width,height,relative,prior_buttons,paused,locked,pcm_u8,pcm_bytes,sample_rem;
    s32 mouse_x,mouse_y,wheel; u32 turn; /* v4 tail padding, posted and yielded */
} Device;
typedef struct WWatch {
    void **list;
    u64 capacity,count,revision;
    uintptr_t stage; u8 *changes;
    u8 *marked;
    u32 *pending,used,limit; /* Arena pages harvested before F6. */
    int valid;
} WWatch;
struct Machine {
    X64Cpu cpu;
    Device d;
    const WProgram *p;
    u8 *image,*ram,*image_access;
    u64 base,capacity;
    u8 *permissions;
    struct WWatch *watch;
    void *space[4];
    VSpace *vspace;
    int live_gl,reuse_gpu;
    void *gl_device,*gl_texture;
    u64 host,committed; /* Host minus guest address, end of usable RAM. */
    FILE *files[FILES64];
    void (*present)(Machine *);
    void (*output)(Machine *,const s16 *,u32);
    void (*pump)(Machine *);
    void (*input_change)(Machine *,u32,u32,u32);
    int stopped,status,posted,working,yielded;
    int steady; /* A check: the guest reads no wall-clock or GPU times. */
    wchar_t saves[260]; /* Play overlay root, empty for scripted runs. */
    const char *procs[160];
    Service vk_service,gl_service,audio_service,dx_service;
    Service dx12_service,xa_service,input_service;
    u32 nlate;
    struct WOwner *owner;
    X64Cpu *parked_main; u32 main_suspend;
    void *gpu,*host_hwnd;
    void (*release)(Machine *),(*before_restore)(Machine *);
    void (*mix_frame)(Machine *);
    u64 (*gpu_size)(Machine *);
    int (*gpu_io)(Machine *,u8 *,int);
    int (*capture_gpu)(Machine *);
    void (*post_gpu)(Machine *,void *);
    int (*restore_gpu)(Machine *);
    u32 left; /* Host-only grant of dispatches after the current one. */
    u8 *dirty_pages; /* Optional host-side Vulkan upload tracking. */
    WEntry *dispatch_cache; /* Immutable code only, outside snapshots. */
    struct W64FastIC *sites;
    u64 generation;
    u32 depth,unsealed,callbacks;
    Service *hot; /* One handler per import, see hot.c. */
    const char *recent[RECENT64]; /* Host-side fault evidence. */
    u32 nrecent; void *fault_handler;
    struct WLive *live; struct WPendingFault *pending_fault;
};
static inline void w_dirty(u8 *p){_InterlockedExchange8((volatile char *)p,1);}
static inline int w_permits(const Machine *m,u64 offset,int wr)
{
    u8 p=m->permissions[offset>>12];
    return !p || p==4 || p==64 || (!wr && (p==2 || p==32));
}
/* Bulk windows require uniform read/write permissions up to the live break.
   Image entries exist only for whole pages covered by a permitted section.
   Never cache the break or dirty tracking across callbacks or rewind. */
u8 *w_mapped(X64Cpu *,u64,u32,int);
static inline int x64_take_leaf(X64Cpu *c)
{
    Machine *m=c->context;
    if(!m->left || c->trap) return 0;
    m->left--;
    return 1;
}
#include "fast_call.h"
/* Hot translated blocks. The full PC guards against collisions. */
enum { DISPATCH_BITS=16 };
static __forceinline WEntry *w_cached(Machine *m,u64 pc)
{
    return m->dispatch_cache+(((u32)pc*2654435761u)>>(32-DISPATCH_BITS));
}
/* Spend a granted dispatch inside the host tail call. Imports are never cached,
   so services, events and the scheduler still run from the dispatcher. */
#ifdef __clang__
#define X64_NEXT(c,known) do{ \
    Machine *host=(c)->context; \
    if(host->left && !host->depth && !(c)->trap){ \
        X64Fn *part=(known); \
        if(!part && host->dispatch_cache){ \
            const WEntry *hit=w_cached(host,(c)->rip); \
            if(hit->pc==(c)->rip) part=hit->run; \
        } \
        if(part){host->left--;__attribute__((musttail)) return part(c);} \
    } \
}while(0)
#else
#define X64_NEXT(c,known) w64_next(c,known)
#endif

X64_MEM_INLINE int x64_window(X64Cpu *c, X64Window *v)
{
    Machine *m=c->context;
    if(c->tick || c->map!=w_mapped || (m->live && m->dirty_pages)) return 0;
    if(m->d.restricted || m->d.brk<ARENA64+4096 || m->d.brk>ARENA64+CAP64) return 0;
    v->origin=ARENA64;
    v->length=m->d.brk-ARENA64;
    v->dirty=m->dirty_pages;
    v->ram=m->ram;
    return 1;
}

X64_MEM_INLINE u8 *w_scalar(X64Cpu *c,u64 a,u32 n,int wr)
{
    Machine *m=c->context;
    u64 off=a-ARENA64;
    if(c->map==w_mapped){
        unsigned in_page=(a&4095)<=4096u-n;
        if(in_page & (unsigned)(off<=m->d.brk-ARENA64-n)){
            if(m->d.restricted && !w_permits(m,off,wr)) return c->map(c,a,n,wr);
            if(wr && m->dirty_pages) w_dirty(m->dirty_pages+(off>>12));
            return m->ram+off;
        }
        u64 r=a-m->base;
        if(r<m->p->length && m->image_access){
            unsigned permitted=(m->image_access[r>>12]>>wr)&1u;
            if(in_page & permitted) return m->image+r;
        }
    }
    return c->map(c,a,n,wr);
}

/* Register frames have no observers and use the host's own page protection.
   W64_IDENTITY places guest memory at its guest addresses, one Machine only. */
_Noreturn void w_observed(void);
void w_seal(Machine *,int);
static __forceinline X64View x64_view(X64Cpu *c)
{
    Machine *m=c->context;
    X64View v;
    if(c->tick) w_observed();
    v.cpu=c;v.image=m->image;
    v.dirty=m->dirty_pages;
#ifdef W64_IDENTITY
    v.host=0;
#else
    v.host=m->host;
#endif
    return v;
}
static __forceinline u8 *w_marked(const X64View *v,u64 a,u32 n,int wr)
{
    Machine *m=v->cpu->context;
    if(m->d.restricted || a-ARENA64>m->d.brk-ARENA64-n) return w_scalar(v->cpu,a,n,wr);
    if(wr && v->dirty) W64_MARK(v,a);
    return (u8 *)(v->host+a);
}
/* Services try many names. Settle most on the first two bytes. */
#define IS(x) (*name==*(x) && (!*name || (name[1]==(x)[1] && !strcmp(name,(x)))))
#define A(i) w_arg(m,(i))
#define U(i) ((u32)A(i))
#define M(a,n) w_ptr(m,(a),(n),1)
#define R(a,n) w_ptr(m,(a),(n),0)
#define GET(a,n) xread(&m->cpu,(a),(n))
#define PUT(a,n,v) xwrite(&m->cpu,(a),(n),(u64)(v))
#define STR(a) w_string(m,(a))
#define BAD64 (~0ull)
u8 *w_ptr(Machine *,u64,u64,int);
char *w_string(Machine *,u64);
wchar_t *w_wide(Machine *,u64);
u64 w_copy(Machine *,const void *,u64);
u64 w_alloc(Machine *,u64);
void w_free(Machine *,u64);
u64 w_resize(Machine *,u64,u64);
int w_load(Machine *,const WProgram *,const u8 *,u64);
int w_load_file(Machine *,const WProgram *,FILE *,u64);
void w_destroy(Machine *);
void w_step(Machine *);
u32 w_advance(Machine *,u32);
u64 w_call(Machine *,u64,u64,u64,u64,u64);
u64 w_arg(Machine *,u32);
double w_double(Machine *,u32);
int w_tls(Machine *,u64);
void w_notify(Machine *,u32);
const WModule *w_image(Machine *,u64);
u64 w_exception(Machine *,const char *);
u64 w_d3d12(Machine *,const char *);
u64 w_input(Machine *,const char *);
u64 w_vendor(Machine *,const char *);
u64 w_virtual(Machine *,const char *);
u64 w_threads(Machine *,const char *);
u64 w_local(Machine *,const char *);
void w_detach(Machine *);
u64 w_platform(Machine *,const char *);
u64 w_offline(Machine *,const char *);
u64 w_xaudio2(Machine *,const char *);
u64 w_d3d11(Machine *,const char *);
u64 w_messages(Machine *,const char *);
u64 w_ui(Machine *,const char *);
u64 w_startup(Machine *,const char *);
u64 w_handle_info(Machine *,const char *);
u64 w_proc(Device *,u64);
void w_client(Device *,u64,s32 at[2]);
u32 w_character(const u8 *keys,u32 vk);
u64 w_windows(Machine *,const char *);
FILE *w_save_open(const wchar_t *,u32);
FILE *w_directory_open(const wchar_t *,int remove);
u64 w_winapi(Machine *,const char *);
u64 w_opengl(Machine *,const char *);
u64 w_audio(Machine *,const char *);
u64 w_registry(Machine *,const char *);
u64 w_save_api(Machine *,const char *);
u64 w_storage(Machine *,const char *);
u64 w_extra(Machine *,const char *);
u64 w_legacy(Machine *,const char *);
u64 w_core(Machine *,const char *);
u64 w_folder(Machine *,const char *);
u64 w_mapping(Machine *,const char *);
int w_close_map(Machine *,u64);
u64 w_file_info(Machine *,const char *);
u64 w_transfer(Machine *,int);
u64 w_async(Machine *,const char *);
int w_close_async(Machine *,u64);
void w_tick_timer(Machine *,u64);
int w_reopen(Machine *);
u64 w_files(Machine *,const char *);
u64 w_stdio(Machine *,const char *);
u64 w_delta(Machine *,const char *);
u64 w_sdl3(Machine *,const char *);
u64 w_vulkan(Machine *,const char *);
u64 w_codecs(Machine *,const char *);
u64 w_module(Machine *,u64),w_module_w(Machine *,u64);
u64 w_lookup(Machine *,u64,u64);
u64 w_open(Machine *,u64,const wchar_t *);
u64 w_sdl2(Machine *,const char *);
u64 w_video(Machine *,const char *);
u64 w_png(Machine *,const char *);
u64 w_sound(Machine *,const char *);
u64 w_net(Machine *,const char *);
u64 w_address(Machine *,const char *);
u64 w_sockets(Machine *,const char *);
u64 w_gdi(Machine *,const char *);
u64 w_winmm(Machine *,const char *);
void w_args(Machine *,const wchar_t *);
int w_path(Machine *,u64,int,wchar_t *);
u32 w_attributes(Machine *,u64,wchar_t *);
const wchar_t *w_saved(Machine *,const wchar_t *);
int w_save_root(Machine *,const char *data);
void w_times(Machine *,void *,u32 n);
FILE *w_file(Machine *,u64);
void w_mix(Machine *,u32);
void w_pump_input(Machine *);
void w_event(Machine *,u32,int);
u64 w_committed(Machine *);
void w_forget_pages(Machine *);
int w_checkpoint(Machine *,u8 *,int);
void w_snapshot(Machine *,u8 *,int);
int w_restore_v3(Machine *,const u8 *,u32);
int w_restore(Machine *,const u8 *,u64);
u64 w_size64(Machine *); u32 w_size(Machine *);
void w_boot(Machine *);
u64 w_spawn(Machine *,u64,u64);
u32 w_schedule(Machine *,u32);
void w_delay(Machine *,u32);
#include "services.h"
#include "live.h"
#endif
