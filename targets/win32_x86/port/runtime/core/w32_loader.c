#include "w32_loader.h"
#include "w32_history.h"
#include "w32_threads.h"

enum { OFF, ATTACH, ACTIVE, DETACH };
typedef struct { u32 phase,refs,generation,disabled,order,pinned; } Status;
static Status status[32];
static u32 serial;
u32 w_loader_lock;

void w_state_loader(Snapshot *s)
{
    SAVE(status); SAVE(serial); SAVE(w_loader_lock);
}

u32 w_owner(u32 addr)
{
    for (u32 i=0;i<w_module_count;++i)
        if (addr-w_modules[i].base<w_modules[i].size) return i;
    return UINT32_MAX;
}

u32 w_instance(u32 addr)
{
    u32 i=w_owner(addr);
    return i<32 && status[i].phase ? status[i].generation : 0;
}

void w_guard(u32 addr,u32 generation)
{
    if (!generation || w_instance(addr)!=generation) w_fail("stale callback",addr);
}

static u32 invoke(u32 i,u32 reason)
{
    WModule *m=w_modules+i;
    u32 args[]={m->base,reason,!reason && status[i].refs ? 1u : 0u};
    if (w_trace) fprintf(stderr,"DllMain %s reason=%u gen=%u ms=%u\n",m->name,reason,status[i].generation,w_ms);
    w_static_call(i,reason);
    return !m->entry || w_callback(m->entry,args,3,0);
}

void w_notify(u32 reason)
{
    ++w_loader_lock;
    u32 bound=reason==2 ? 0 : UINT32_MAX;
    for (;;) {
        u32 next=0;
        for (u32 i=1;i<w_module_count;++i) {
            Status *s=status+i;
            if (s->phase!=ACTIVE || (reason && s->disabled)) continue;
            if (reason==2 ? s->order>bound && (!next || s->order<status[next].order)
                          : s->order<bound && (!next || s->order>status[next].order)) next=i;
        }
        if (!next) break;
        bound=status[next].order;
        if (!reason) status[next].phase=DETACH;
        invoke(next,reason);
    }
    w_static_call(0,reason);
    --w_loader_lock;
}

static void drop(u32 i)
{
    Status *s=status+i;
    if (s->pinned || --s->refs) return;
    s->phase=DETACH;
    invoke(i,0);
    s->phase=OFF;
    w_static_drop(i);
    w_unmap(w_modules[i].base,w_modules[i].size);
    for (u32 k=w_module_count-1;k;k--) if (w_modules[i].dependencies&(1u<<k)) drop(k);
}

static int busy(u32 i)
{
    if (status[i].pinned || status[i].refs>1) return 0;
    for (u32 t=0;t<17;++t) if (threads[t].depth[i]) return 1;
    for (u32 k=1;k<w_module_count;++k)
        if ((w_modules[i].dependencies&(1u<<k)) && busy(k)) return 1;
    return 0;
}

static u32 acquire(u32 i)
{
    WModule *m=w_modules+i;
    Status *s=status+i;
    if (s->phase==ACTIVE) {
        if (!s->pinned) ++s->refs;
        return m->base;
    }
    if (s->phase) return w_error(1114);
    s->phase=ATTACH;
    s->disabled=s->pinned=0;
    if (!++s->generation) w_fail("module generation",i);
    u32 k;
    for (k=1;k<w_module_count;++k)
        if ((m->dependencies&(1u<<k)) && !acquire(k)) goto rollback;
    w_map_module(i);
    w_static_map(i);
    if (invoke(i,1)) {
        s->phase=ACTIVE; s->order=++serial; s->refs=1;
        return m->base;
    }
    invoke(i,0);
    w_static_drop(i);
    w_unmap(m->base,m->size);
rollback:
    while (--k) if (m->dependencies&(1u<<k)) drop(k);
    s->phase=OFF;
    return w_error(1114);
}

void w_loader_start(void)
{
    w_static_map(0);
    status[0]=(Status){ACTIVE,1,1,1,0,0};
    ++w_loader_lock;
    for (u32 i=1;i<w_module_count;++i)
        if ((w_modules->dependencies&(1u<<i)) && !acquire(i)) w_fail("dependency attach",i);
    w_static_call(0,1);
    --w_loader_lock;
}

u32 w_guest_proc(u32 base,const char *name,u32 ordinal)
{
    u32 i=w_owner(base);
    if (i>=32 || base!=w_modules[i].base || !status[i].phase) return 0;
    if (name && *name=='#') { ordinal=strtoul(name+1,NULL,10); name=NULL; }
    for (u32 j=0;j<w_modules[i].exports;++j) {
        const WExport *e=w_export_row(i,j);
        if (name ? *name && !strcmp(e->name,name) : e->ordinal==ordinal) return base+e->rva;
    }
    return 0;
}

int w_module_file(const char *path,char file[260])
{
    if ((path[0]=='C' || path[0]=='c') && path[1]==':') path+=2;
    const char *leaf=path;
    for (const char *p=path;*p;++p) {
        if (*p!='/' && *p!='\\') continue;
        if (p-leaf==2 && leaf[0]=='.' && leaf[1]=='.') return 0;
        leaf=p+1;
    }
    size_t len=strlen(leaf);
    int suffix=strchr(leaf,'.')==NULL;
    /* Strip a final dot only after deciding whether to supply .dll. */
    if (len && leaf[len-1]=='.') --len;
    if (!len || len+(suffix ? 4 : 0)>=260 || strchr(leaf,':')) return 0;
    memcpy(file,leaf,len);
    memcpy(file+len,suffix ? ".dll" : "",suffix ? 5 : 1);
    return 1;
}

static u32 library(const char *path,int load)
{
    char file[260];
    if (!w_module_file(path,file)) return w_error(126);
    for (u32 i=0;i<w_module_count;++i) {
        if (_stricmp(file,w_basename(w_modules[i].name))) continue;
        if (load && i) return acquire(i);
        return status[i].phase ? w_modules[i].base : w_error(126);
    }
    u32 id=w_system_module(file);
    return id ? id : w_error(126);
}

u32 w_load_delayed(const char *path)
{
    ++w_loader_lock;
    u32 module=library(path,1);
    --w_loader_lock;
    return module;
}

static u32 named_module(u32 p,int wide,int load)
{
    if (!p) return load ? w_error(126) : w_base;
    char text[1024];
    if (wide && !w_narrow_into(p,text)) return w_error(126);
    const char *path=wide ? text : w_str(p);
    ++w_loader_lock;
    u32 result=library(path,load);
    --w_loader_lock;
    if (w_trace) fprintf(stderr,"module %s id=%08x ms=%u\n",path,result,w_ms);
    return result;
}

static u32 handle_ex(const u32 *a,int wide)
{
    enum { PIN=1, UNCHANGED=2, FROM_ADDRESS=4 };
    u32 flags=a[0],p=a[1],out=a[2],base;
    if (!out || (flags&~7u) || (flags&3)==3) return w_error(87);
    if (flags&FROM_ADDRESS) {
        u32 i=w_owner(p);
        base=i<32 && status[i].phase ? w_modules[i].base : 0;
    } else base=named_module(p,wide,0);
    wr32(out,base);
    if (!base) return w_error(126);
    u32 i=w_owner(base);
    if (i && i<32 && !(flags&UNCHANGED)) {
        if (flags&PIN) status[i].pinned=1;
        else if (!status[i].pinned) ++status[i].refs;
    }
    return 1;
}

u32 w_loader(WApi api,const u32 *a)
{
    u32 h=a[0],i=w_owner(h);
    int valid=i<32 && h==w_modules[i].base && status[i].phase;
    if (api==A_GetModuleHandleExA || api==A_GetModuleHandleExW)
        return handle_ex(a,api==A_GetModuleHandleExW);
    if (api==A_GetModuleHandleA || api==A_GetModuleHandleW)
        return named_module(h,api==A_GetModuleHandleW,0);
    if (api==A_LoadLibraryA || api==A_LoadLibraryW || api==A_LoadLibraryExA || api==A_LoadLibraryExW)
        return named_module(h,api==A_LoadLibraryW || api==A_LoadLibraryExW,1);
    if (api==A_GetProcAddress) {
        const char *name=a[1]>65535 ? w_str(a[1]) : NULL;
        u32 addr=valid ? w_guest_proc(h,name,a[1]) : name ? w_export(h,name) : w_ordinal(h,a[1]);
        if (w_trace) fprintf(stderr,"export %08x %s target=%08x ms=%u\n",h,name ? name : "#",addr,w_ms);
        return addr ? addr : w_error(127);
    }
    if (api==A_GetModuleFileNameA) {
        const char *name=!h ? w_exe : valid ? w_modules[i].name : w_system_name(h);
        if (!name) return w_error(126);
        char path[300];
        u32 n=(u32)snprintf(path,sizeof path,GUEST_ROOT "%s",name);
        for (char *p=path;*p;++p) if (*p=='/') *p='\\';
        if (n>=a[2]) { n=a[2]; w_error(122); }
        if (a[2]) memcpy(w_ptr(a[1],n<a[2] ? n+1 : n,1),path,n<a[2] ? n+1 : n);
        return n;
    }
    if (!valid || !i) return w_system_name(h) ? 1 : w_error(126);
    if (api==A_DisableThreadLibraryCalls) { if (w_static_active(i)) return w_error(87); status[i].disabled=1; return 1; }
    if (status[i].phase!=ACTIVE || busy(i)) return w_error(170);
    ++w_loader_lock;
    drop(i);
    --w_loader_lock;
    if (w_trace) fprintf(stderr,"free %08x refs=%u gen=%u ms=%u\n",h,status[i].refs,status[i].generation,w_ms);
    return 1;
}
