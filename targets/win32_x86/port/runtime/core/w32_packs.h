#ifndef W32_PACKS_H
#define W32_PACKS_H
#include "w32.h"

struct Snapshot;
typedef struct WObject WObject;
typedef u32 WMethod(WObject *o,u32 slot,const u32 *args);
typedef struct {
    u32 type;
    WMethod *method;
    void (*drop)(WObject *);
    u8 words[128]; /* includes this, zero means unsupported */
} WClass;

typedef struct {
    const WClass *classes; /* zero-terminated, optional for non-COM packs */
    void (*state)(struct Snapshot *);
    void (*focus)(u32 on);
    void (*event)(u32 mouse,u32 offset,u32 value);
    void (*tick)(u32 ms);
    void (*pause)(void);
    void (*close)(void);
    u32 (*activate)(u32 cls,u32 iid,u32 out);
    u32 (*ordinal)(u32 module,u32 ordinal);
} WPack;

/* A single layout for all independently linked packs. */
#include "../ddraw/w32_ddraw.h"
#include "../input/w32_input.h"
#include "../audio/w32_audio.h"
#include "../gdi/w32_gdi.h"
#include "../net/w32_net.h"
#include "../avi/w32_avi.h"
#include "../d3d_common/w32_d3d_common.h"
#include "../d3d7/w32_d3d7.h"
#include "../d3d9/w32_d3d9.h"
#include "../d3dx9/w32_d3dx9.h"
#include "../gl/w32_gl.h"
struct WObject {
    /* owned: references held by a parent that the guest neither sees nor frees. */
    u32 va,type,refs,flags,data,bytes,locked,owned;
    union {
        u32 unused;
        WMovie movie;
        WState_ddraw ddraw;
        WState_input input;
        WState_audio audio;
        WState_gdi gdi;
        WState_net net;
        WState_avi avi;
        WState_d3d_common d3d_common;
        WState_d3d7 d3d7;
        WState_d3d9 d3d9;
        WState_d3dx9 d3dx9;
        WState_gl gl;
    };
};
typedef struct { const char *dll,*name; u32 words; WHandler *handler; } Descriptor;
extern const Descriptor w_registry_entries[A_count];
#define W32_PACK(name) extern const WPack w_pack_##name;
W32_PACK(ddraw)
W32_PACK(input)
W32_PACK(audio)
W32_PACK(gdi)
W32_PACK(net)
W32_PACK(avi)
W32_PACK(d3d_common)
W32_PACK(d3d7)
W32_PACK(d3d9)
W32_PACK(d3dx9)
W32_PACK(gl)
#undef W32_PACK
enum { W_SHELL_ALLOC=255 };
extern const WPack *const w_packs[];
enum { W_OBJECTS=8192 };
extern const u32 w_object_limit;
/* The heap and every COM object stay between 0x20000000 and here. */
#define W_HEAP_LIMIT 0x70000000u
extern WObject w_objects[W_OBJECTS];
extern u32 w_object_count;
int w_guid(u32 va,const u32 id[4]);
u32 w_query(WObject *o,const u32 *a,int match);
void w_reindex_objects(void);
WObject *w_lookup_object(u32 va);
WObject *w_object(u32 va,u32 type);
WObject *w_create(u32 type,u32 out);
void w_release(WObject *o);
#endif
