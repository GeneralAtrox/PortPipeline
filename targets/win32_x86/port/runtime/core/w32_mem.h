/* Checked scalar memory for the Win32 runtime and generated guest code.
 * Nearest existing: xb_rt.h declares the portable out-of-line ABI. */
#ifndef W32_MEM_H
#define W32_MEM_H
/* Only complete, permitted accesses within a single page are direct.
 * All code writes and split accesses go through w_ptr. */
#define W_LIMIT 0x7fff0000u
#define W_ARENA_BYTES 0x100010000ULL
#define W_PAGES (W_LIMIT/4096u)
#if defined(W_CHECKED_MEM) && W_CHECKED_MEM || defined(XBX86_PORT) && XBX86_PORT
#undef W_FLAT_ARENA
#define W_FLAT_ARENA 0
#elif !defined(W_FLAT_ARENA)
#define W_FLAT_ARENA 1
#endif
extern u8 *w_ram,w_prot[W_PAGES],w_text_page[W_PAGES];
extern u8 w_dirty[W_PAGES];
extern volatile u32 w_code_gen;
void w_veh_install(void);
int w_guard_write(u32 page);
int w_view_fault(u32 va);
void w_view_reserve(u32 va,u32 size);
extern u8 w_lazy[W_PAGES];
static __forceinline u8 *w_direct(u32 a,u32 n,int write)
{
    if (a<W_LIMIT && (a&4095)<=4096-n && (w_prot[a>>12]&(write ? 0xcc : 0xee)) &&
        (!write || !w_text_page[a>>12])) return w_ram+a;
    return NULL;
}
static __forceinline u32 w_get8(const u8 *p) { return *p; }
static __forceinline u32 w_get16(const u8 *p) { u16 v; memcpy(&v,p,2); return v; }
static __forceinline u32 w_get32(const u8 *p) { u32 v; memcpy(&v,p,4); return v; }
static __forceinline void w_put8(u8 *p,u32 v) { *p=(u8)v; }
static __forceinline void w_put16(u8 *p,u32 v) { u16 x=(u16)v; memcpy(p,&x,2); }
static __forceinline void w_put32(u8 *p,u32 v) { memcpy(p,&v,4); }

/* Keep the ABI functions for core routines compiled before this header.
 * Use memcpy even on x64: unaligned guest addresses are legal. */
#define W_SCALAR(bits,type) \
static __forceinline u32 w32_r##bits(u32 a) \
{ \
    u8 *p=w_direct(a,sizeof(type),0); \
    return p ? w_get##bits(p) : rd##bits(a); \
} \
static __forceinline void w32_w##bits(u32 a,u32 v) \
{ \
    u8 *p=w_direct(a,sizeof(type),1); \
    if (p) w_put##bits(p,v); else wr##bits(a,v); \
}
W_SCALAR(8,u8)
W_SCALAR(16,u16)
W_SCALAR(32,u32)
#undef W_SCALAR

/* A split qword must retain the original pair of dword accesses,
 * including the location of a second fault and any first write. */
static __forceinline u64 w32_r64(u32 a)
{
    u8 *p=w_direct(a,8,0);
    if (!p) return XB_RD64(a);
    u64 v;
    memcpy(&v,p,8);
    return v;
}

static __forceinline void w32_w64(u32 a,u64 v)
{
    u8 *p=w_direct(a,8,1);
    if (p) memcpy(p,&v,8);
    else { wr32(a,(u32)v); wr32(a+4,(u32)(v>>32)); }
}

#ifndef W32_MEM_ABI
#define rd8 w32_r8
#define rd16 w32_r16
#define rd32 w32_r32
#define wr8 w32_w8
#define wr16 w32_w16
#define wr32 w32_w32
#undef XB_RD64
#define XB_RD64 w32_r64
#endif
#endif
