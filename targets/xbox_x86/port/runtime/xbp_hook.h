#ifndef XBP_HOOK_H
#define XBP_HOOK_H
#include "xb_rt.h"

/* Guest thread only. One owner per translated entry. The original thunk bypasses
 * just this invocation. Context must outlive any suspended guest calls. */
typedef void (*XbpOrigFn)(XbCpu *cpu);
typedef void (*XbpPreFn)(XbCpu *cpu, u32 addr, void *ctx);
typedef void (*XbpPostFn)(XbCpu *cpu, u32 addr, void *ctx);
typedef void (*XbpAroundFn)(XbCpu *cpu, u32 addr, XbpOrigFn orig, void *ctx);
int xbp_hook_add(u32 owner, u32 addr, XbpPreFn pre, XbpPostFn post, XbpAroundFn around, void *ctx);
void xbp_hook_remove(u32 owner);
extern u32 xbp_hook_count;
extern u8 *xbp_fn_hooked;
void xbp_hook_invoke(XbCpu *cpu, u32 index);

/* Borrowed D3D11 view, retained by the add-on through the draw. NULL falls
 * through to retail. The hash includes every mip and any palette. */
struct ID3D11ShaderResourceView;
typedef struct ID3D11ShaderResourceView *(*XbpTexFn)(u64 hash, u32 w, u32 h, u32 fmt, int style);
int xbp_tex_hook_add(u32 owner, XbpTexFn fn);
extern XbpTexFn xbp_tex_hook;

/* Boot-only. The base still owns sampling and seats 5..8. Replacement bytes
 * are immutable and borrowed until xbp_hook_remove(owner). */
int xbp_pads_add(u32 owner);
extern u32 xbp_pads_owner;
/* Guest thread only. Uses the same sample and seat routing as XInput. */
u32 xbp_pad_mask(void);
/* Optional local P1 mouse adapter, after sampling and before state recording. */
typedef void (*XbpAimFn)(s8 *rx, s8 *ry, u8 *lt, u8 *rt);
extern XbpAimFn xbp_aim_hook;
/* Opt in at startup. Hand a same-image XLaunch page to the new guest. */
int xbp_relaunch_enable(void);
void xbp_relaunch(u32 page_slot);
/* Boot: hook the methods game.json "hidden_menu_items" names (xbp_menu_hide.c); nothing without the key. */
void xbp_menu_hide_start(void);
/* One title callback after the registry resolves all choices, before the
 * first disk access and before capturing the rewind boot image. */
extern void (*xbp_addons_ready)(void);
/* Last step of boot-only registration. Profile stays bound until process exit. */
int xbp_hdd_isolate(const char *profile);
int xbp_disc_hook_add(u32 owner, const char *path, const void *bytes, u32 size);
/* Local edits disappear on room reset and return on the next offline boot. */
int xbp_disc_local_add(u32 owner, const char *path, const void *bytes, u32 size);
void xbp_disc_hook_remove(u32 owner);
#endif
