void w_hardware(Machine *,u32,u64,u32);
u32 w_page_fault(Machine *,u64,u32,int,u64 *);
#define PAGE_STACK_RESERVE64 253
void w_stack_init(Machine *,u64,u64);
void w_stack_release(Machine *,u64);
u64 w_jump(Machine *,const char *);
u64 w_heap_alloc(Machine *,u64);
u64 w_heap_size(Machine *,u64);
u64 w_heap_resize(Machine *,u64,u64,u32);
/* Internal services shared by the Win64 runtime packs. */
u64 w_module_filename(Machine *,int);
u64 w_thread_list(Machine *,const char *);
/* Rewindable USER32 metadata in the main TEB extension. Class records
   are WNDCLASSEXW values, followed by per-window atom and pixel format. */
#define W_CLASSES (STACK64+0x2000)
#define W_CLASS(i) (W_CLASSES+80ull*(i))
#define W_ATOM(i) (W_CLASSES+1280+4ull*(i))
#define W_PIXEL(i) (W_CLASSES+1344+4ull*(i))
#define W_RECIPIENT(i) (W_CLASSES+1408+8ull*(i))
#define W_RAW_TARGET(i) (W_CLASSES+2432+8ull*(i))
#define W_GAMMA (W_CLASSES+2448)
#define W_MAIN_THREAD (STACK64+0x1b00)
int w_stamps(Machine *,const wchar_t *,void *);
void w_move_times(Machine *,const wchar_t *,const wchar_t *);
int w_canonical(Machine *,const wchar_t *,wchar_t *);
/* Reserved offsets in guest scratch hold F6 roots, never host pointers. */
enum { W_TEB_UNCAUGHT=0x1a10,W_TEB_GUI=0x1a18 };
enum { W_EXTRAS=384,W_PIPES=392,W_APP_ID=408,W_CAPTURE=448,W_DPI=456,W_TABLES=464,W_TASKS=472,W_MODULES=480,
       W_NAMES=488,W_TIMES=496,W_PURE=504 };
u64 w_named(Machine *,u64,u64,u32,int);
int w_forget_name(Machine *,u64);
int w_ready(Machine *,u64,int);
int w_alert(Machine *);
void w_poll_tasks(Machine *);
u8 *w_try_ptr(Machine *,u64,u64,int);
#define MFPROC (PROC64+0xc0000)
void w_mf_tick(Machine *);
u64 w_mf_method(Machine *,u32);
u64 w_media_foundation(Machine *,const char *);
u64 w_eos_offline(Machine *,const char *);
u64 w_modio_offline(Machine *,const char *);
u64 w_stove_offline(Machine *,const char *);
u64 w_steam_offline(Machine *,const char *);
u64 w_playfab_offline(Machine *,const char *);
u64 w_presence_offline(Machine *,const char *);
u64 w_profiling(Machine *,const char *);
u64 w_video_io(Machine *,const char *);
u64 w_directml(Machine *,const char *);
#define FXPROC (PROC64+0xa0000)
#define BLOBPROC (PROC64+0xb0000)
void w_pad_tick(Machine *);
void w_finish_dns(Machine *);
void w_drain_input(Machine *);
void w_hotkey(Machine *,u32,u32);
u32 w_usage(u32,int);
u32 w_vk(u32);
int w_submit(Machine *,u64,u64,u64);
void w_pending(Machine *,u64);
void w_block(Machine *);
void w_stalled(Machine *);
int w_take(Machine *,u64 a,int cs,int shared);
void w_release(Machine *,u64 a,int cs,int shared);
Service w_hot(const WImport *);
/* Hot imports know the operation up front. Always sample the current TEB
   and allocation mask, including after a worker switch or F6 restore. */
static __forceinline u64 w_local_op(Machine *m,const Device *d,int fiber,int set,int clear_error,u32 *err)
{
    u32 i=(u32)m->cpu.rcx;
    u64 mask=fiber?d->fls_mask:d->tls_mask;
    if(i>=64 || !(mask&(1ull<<i))){*err=87;return 0;}
    u64 slot=m->cpu.gs_base+(fiber?0x1800:0x1480)+8*i;
    if(set){PUT(slot,8,m->cpu.rdx);return 1;}
    if(clear_error) *err=0;
    return GET(slot,8);
}
static __forceinline u64 w_local_value(Machine *m,int fiber,int set,int clear_error)
{
    u32 error=0;
    u64 value=w_local_op(m,&m->d,fiber,set,clear_error,&error);
    if(clear_error || error) PUT(m->d.scratch+48,4,error);
    return value;
}
/* A 60 Hz present fills only the time left to the next refresh. Keep the
   schedule in the snapshot, advancing at least 1 ms and rebasing after loads. */
static inline void w_refresh(Device *d)
{
    d->refresh+=(++d->frames%3)?17:16;
    if(++d->ms<d->refresh) d->ms=d->refresh;
    else if(d->ms-d->refresh>100) d->refresh=d->ms;
}
/* Polls advance one microsecond until the next virtual millisecond
   catches up. Do not add all past polls again after every delay. */
static inline u64 w_clock_us(const Device *d)
{
    u64 floor_us=1000ull*d->ms;
    return d->counter>floor_us?d->counter:floor_us;
}
static inline u64 w_tick_us(Device *d)
{
    u64 next=d->counter+1;
    d->counter=next>1000ull*d->ms?next:1000ull*d->ms;
    return d->counter;
}
void w_report(Machine *);
u64 w_security(Machine *m,u32 method);
u64 w_security_lookup(const char *name);
u64 w_stream(Machine *,u64,u64);
const u8 *w_stream_rest(Machine *,u64,u64 *);
int w_stream_write(Machine *,u64,const u8 *,u64);
u64 w_stream_method(Machine *,u32);
u64 w_gdiplus(Machine *,const char *);
u32 w_route_load(const char *);
int w_route_has_shots(void);
const char *w_route_play(Machine *);
u64 w_display_config(Machine *,const char *);
u64 w_fibers(Machine *,const char *);
u64 w_pipes(Machine *,const char *);
u64 w_paths(Machine *,const char *);
u64 w_pe_resources(Machine *,const char *);
u64 w_scheduling(Machine *,const char *);
u64 w_automation(Machine *,const char *);
u64 w_identity(Machine *,const char *);
u64 w_providers(Machine *,const char *);
u64 w_calendar(Machine *,const char *);
const wchar_t *w_env_block(Machine *);
u64 w_nt_file(Machine *,const char *);
u64 w_shell_items(Machine *,const char *);
u64 w_process_info(Machine *,const char *);
u64 w_event_log(Machine *,const char *);
u64 w_drawing(Machine *,const char *);
u64 w_dialogs(Machine *,const char *);
u64 w_vcruntime(Machine *,const char *);
u64 w_address_ex(Machine *,const char *);
u64 w_debug_info(Machine *,const char *);
u64 w_debug_layer(Machine *,const char *);
u64 w_diagnostics(Machine *,const char *);
u64 w_effects(Machine *,const char *);
u64 w_interop(Machine *,const char *);
u64 w_joysticks(Machine *,const char *);
u64 w_peripherals(Machine *,const char *);
u64 w_socket_ex(Machine *,const char *);
u64 w_spatial(Machine *,const char *);
u64 w_winrt(Machine *,const char *);
u64 w_ucrt(Machine *,const char *);
int uc_reopen(Machine *);
void uc_env_changed(Machine *);
Service uc_shared(const char *);
