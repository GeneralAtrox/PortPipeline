#ifndef W32_H
#define W32_H
#include "xb_rt.h"
#include "xb_seh.h"
#include "xb_x87_inline.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct { u32 slot; const char *dll, *name; u32 hmod,data_va; } WImport;
extern const char w_exe[], w_sha[], w_loaded_sha[];
extern const u32 w_entry, w_base, w_size, w_entries_count, w_imports_count;
const XbEntry *w_entries(u32 i);
const WImport *w_imports(u32 i);

typedef enum {
#define API(d,n,c,g) A_##n,
#include "w32_api.inc"
#undef API
    A_count
} WApi;
typedef u32 WHandler(WApi api, const u32 *a);
WHandler w_diagnostics,w_crt,w_platform,w_symbols,w_display_api,w_version;
void w_platform_init(void);
void w_mode_shape(u32 width,u32 height);
u32 w_display_cap(u32 index,u32 fallback);
u32 w_crt_export(const char *name);
WHandler w_map_key,w_desktop,w_controls,w_menu,w_classic,w_mfc;
WHandler w_automation;
WHandler w_shell_path,w_concurrency,w_fls,w_regional,w_text,w_window_api,w_identity,w_integration;
struct Snapshot;
void w_state_fls(struct Snapshot *s);
void w_fls_exit(void);
void w_state_classic(struct Snapshot *s);
WHandler w_registry,w_wide,w_profile;
const wchar_t *w_utf16(u32 p);
u32 w_narrow(u32 p);
void w_registry_load(void);
void w_registry_commit(void);
void w_install(const char *key);
int w_game_size(const char *value);
extern const char *w_install_key;
WHandler w_process, w_tls, w_sync, w_virtual, w_console, w_time, w_file, w_find,
         w_message, w_user, w_winmm, w_loader, w_heap, w_nls, w_environment, w_os, w_ole, w_extended,
         w_hash_api, w_resource, w_mapping, w_os_ui, w_security, w_read_ex, w_wide_find, w_path_api, w_dialog, w_pipe;
const char *w_cwd(void);

enum { W_END = 0x7ffffffc, W_FILE = 1, W_FIND, W_EVENT, W_MUTEX, W_THREAD, W_DIGEST, W_PROVIDER, W_MAPPING, W_TOKEN, W_PIPE, W_SEMAPHORE };
typedef struct {
    XbCpu cpu;
    u32 apartment, ole, tid, teb, irq_disabled, eflags_id, target, site, token, ret, start, param, done, suspended, exit_code, priority, locale;
    u32 depth[32],start_generation, fault_pc, seh_busy, seh_depth;
    void *fiber;
} WThread;
extern WThread *w_thread;
typedef struct {
    u32 type, refs, owner, count, manual, access,share,overlay;
    u64 position,length,modified;
    void *data;
    char name[260];
} WHandle;
WHandle *w_handle(u32 id, u32 type);
u32 w_new(u32 type, void *data);
void w_close(u32 id);
void w_find_close(void *p);
void w_threads(void);
__declspec(noreturn) void w_run(void);
void w_park(void);
u32 w_journal(WApi api,const u32 *args,WHandler *handler);
void w_yield(void);
void w_teb(WThread *t, u32 tid, u32 stack_size);
u32 w_seh(const u32 *a);
u32 w_error(u32 error);
void w_crash_init(void);
void w_diagnostic(const char *why,u32 va,u32 code);
__declspec(noreturn) void w_fail(const char *why, u32 va);
__declspec(noreturn) void w_finish(u32 status);
void w_load(const char *path,const char *media);
extern const char *w_tail;
void w_memory(void);
void w_map(u32 va, u32 size, u32 protect, int code);
u8 *w_ptr(u32 va, u32 size, int write);
u8 *w_span(u32 va, u32 size, int write);
#include "w32_mem.h"
u32 w_try_alloc(u32 size);
u32 w_alloc(u32 size);
const char *w_str(u32 va);
u32 w_string(const char *s);
u32 w_module(const char *name);
u32 w_ordinal(u32 module,u32 ordinal);
u32 w_export(u32 module, const char *name);
void w_import(XbCpu *c, u32 index, int dynamic);
void w_ret(u32 esp);
extern u32 w_generation[W_PAGES+1],w_changed;
int w_diff(u32 pc,u32 n);
int w_code_page(u32 addr);
u32 w_setter_size(u32 addr);
int w_checked_setter(u32 addr);
static __forceinline int w_live(u32 pc)
{
    return w_changed && pc<W_LIMIT && (w_generation[pc>>12] || ((pc&4095)>4081 && w_generation[(pc>>12)+1]));
}
void w_execute(XbCpu *c,u32 pc);
void w_continue(XbCpu *c,u32 expected);
void w_invoke(XbCpu *c, u32 target, u32 site);
u32 w_callback(u32 target, const u32 *args, u32 count, int thread_start);
void w_abi(XbCpu *c, u32 result, u32 words);
void w_args(XbCpu *c, u32 *args, u32 words);
extern u32 w_ms, w_budget, w_frames, w_nonblank;
extern int w_headless, w_trace, w_trace_calls, w_first;
void w_advance(u32 ms);
typedef struct WScope {
    jmp_buf host;
    struct WScope *parent;
    const XbSehOwner *owner;
    u32 node, previous, generation;
    u32 target, site, token, depth[32];
} WScope;
void w_scope_begin(WScope *scope);
WScope *w_scope_current(void);
void w_scope_restore(WScope *scope);
void w_seh_enter(XbCpu *c,const XbSehOwner *owner);
void w_context(const XbCpu *c,u32 ctx,u32 pc);
void w_access_fault(u32 va,int write);
void w_scope_end(WScope *scope);
void w_bind_msvc(XbCpu *c,u32 resume);
void w_bind_jump(XbCpu *c,u32 resume);
void w_msvc_transfer(XbCpu *c,u32 target);
void w_jump_return(XbCpu *c);
u32 w_landing(void);
/* Defined by the generated registration unit. */
extern const int w_has_audio,w_has_gdi,w_has_net,w_has_avi,w_has_gl;
extern const int w_has_d3d_common,w_has_d3d7,w_has_d3d9;
void w_pack_tick(u32 ms);
void w_pack_pause(void);
void w_pack_close(void);
void w_pack_focus(u32 on);
void w_pack_event(u32 mouse,u32 offset,u32 value);
void w_present_gpu(u32 addr,u32 width,u32 height,const u32 *xrgb);
void w_present_bottom_up(u32 addr,u32 width,u32 height,const u32 *pixels);
void w_present_dib(u32 addr,u32 width,u32 height,const u8 *pixels,const u8 *palette);
void w_present_indexed(u32 addr,u32 width,u32 height,u32 pitch,const u8 *indices,const u8 *palette);
void w_roots(const char *media,const char *save,const char *disc,const char *label);
u32 w_hash(u32 hash, const void *bytes, u32 size);

extern u32 w_pcm_hash;
extern u64 w_samples,w_nonzero_samples;
extern int w_replaying;
extern u32 w_focused,w_x,w_y;
void w_focus(u32 on);
void w_key(u32 scan,u32 down);
void w_input_init(void);
void w_poll_input(void);
void w_replay_input(void);
void w_transition(u32 kind,u32 code,u32 value);
void w_apply(u32 kind,u32 code,u32 value);
void w_clear_keys(void);
void w_method(XbCpu *c, u32 token);
void w_cursor(u32 x,u32 y);
u32 w_client_point(void);
u32 w_screen_dc(u32 dc);
u32 w_send_to(u32 hwnd,u32 msg,u32 wp,u32 lp);
void w_post(u32 msg, u32 wp, u32 lp);
u32 w_send(u32 msg, u32 wp, u32 lp);
extern u32 w_window, w_proc, w_width, w_height;
#endif
