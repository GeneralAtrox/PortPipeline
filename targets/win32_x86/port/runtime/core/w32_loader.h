#ifndef W32_LOADER_H
#define W32_LOADER_H
#include "w32.h"
#define GUEST_ROOT "C:" "\\" /* virtual guest drive */
typedef struct {
    u32 base,preferred,size,entry,first,count,offset,exports,dependencies;
    char name[260],sha[65],mapped[65];
    u8 padding[2];
} WModule;
typedef struct { u32 ordinal,rva; char name[248]; } WExport;
extern WModule w_modules[32];
static inline const char *w_basename(const char *name)
{
    for (const char *p=name;*p;++p) if (*p=='/' || *p=='\\') name=p+1;
    return name;
}
u32 w_system_module(const char *dll);
int w_narrow_into(u32 p,char text[1024]);
int w_module_file(const char *path,char file[260]);
const WExport *w_export_row(u32 module,u32 index);
extern u32 w_module_count;
void w_map_module(u32 id);
/* Writable code: mark functions that may patch themselves, catch one that does. */
void w_own_writes(u32 va,u32 size);
void w_own_code(u32 va);
void w_unmap(u32 va,u32 size);
u32 w_load_delayed(const char *path);
void w_static_map(u32 id);
void w_static_drop(u32 id);
void w_static_thread(WThread *t);
void w_static_call(u32 id,u32 reason);
int w_static_active(u32 id);
void w_loader_start(void);
void w_notify(u32 reason);
u32 w_guest_proc(u32 base,const char *name,u32 ordinal);
u32 w_owner(u32 addr);
u32 w_instance(u32 addr);
void w_guard(u32 addr,u32 generation);
const char *w_system_name(u32 id);
extern u32 w_loader_lock;
typedef struct WReturn WReturn;
WReturn **w_returns(void);
u32 w_bounded_call(XbCpu *c,u32 target);
int w_seh_precise(const XbSehOwner *owner);
#endif
