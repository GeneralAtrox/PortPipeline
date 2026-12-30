#include "w32_history.h"
#include "present_cpu.h"
#include "region_guard.h"
#include "scene_dump.h"

const SceneField scene_fields[1]={0};
const SceneRule scene_rules[1]={0};
const SceneCount scene_counts[1]={0};
const char *const scene_task_keys[1]={NULL};
const u32 scene_field_count=0,scene_rule_count=0,scene_task_count=0,scene_count_count=0,scene_log_every=0;
const char scene_root[]="";

void port_exit(const char *why,int code)
{
    fprintf(stderr,"port exit %s\n",why ? why : "");
    if (code) w_diagnostic(why,w_thread->target,(u32)code);
    w_finish((u32)code);
}

#ifdef W32_PC_PROFILE
#include "setup/w32_setup.h"
#define W32_VERSION pc_version
#else
#define W32_VERSION "PE32 M2"
#endif

const PortConsole port_console={"win32_x86","Win32",w_exe,W32_VERSION,640,480,60,0,0,NULL,NULL,NULL};
const PortOptions port_console_options={0}, port_game_options={0};
const PortMenuItem *console_menu_extra(unsigned *n) { *n=0; return NULL; }
const PortMenuItem *game_menu_extra(unsigned *n) { *n=0; return NULL; }
const PortAction *console_actions(unsigned *n) { *n=0; return NULL; }
u32 port_vblank_count(void) { return w_selected ? w_selected : w_frames; }
const u8 *console_guest_ptr(u32 va,u32 size) { return w_span(va,size,0); }
void console_scene_extra(struct Json *j) { (void)j; }
void console_replay_args(struct Json *j,int after) { (void)j; (void)after; }
void console_watch(u32 word,u32 tick) { (void)word; (void)tick; }
int console_poke(u32 addr,u8 value) { (void)addr; (void)value; return 0; }
int console_lockstep_pad(HostPad *pad) { (void)pad; return 0; }
s32 console_lockstep_timer(s32 live) { return live; }
int console_lockstep_time(HostTime *t) { (void)t; return 0; }
void console_pads_changed(void) {}
int console_install(const char *image,const char *work,const char *assets)
{
#ifdef W32_PC_PROFILE
    return pc_install(image,work,assets);
#else
    (void)image; (void)work; (void)assets; return -1;
#endif
}

int console_check_image(const char *image)
{
    FILE *f=port_fopen(image,"rb");
    if (!f) return 4;
    fseek(f,0,SEEK_END);
    long size=ftell(f);
    rewind(f);
    char hash[65];
    void *buf=size>0 ? malloc((size_t)size) : NULL;
    int ok=buf && fread(buf,1,(size_t)size,f)==(size_t)size &&
        port_sha256_hex(buf,(size_t)size,hash) && !strcmp(hash,w_sha);
    free(buf); fclose(f);
    return ok ? 0 : 5;
}

int console_present_option(const char *arg,const char *value) { (void)arg; (void)value; return 0; }
void console_present_over(void *buffer) { (void)buffer; }
void console_present_release(void) {}
int console_widens(void) { return 0; }
void extra_set_fps(unsigned fps) { cpu_present_set_fps(fps); }
unsigned extra_fps(void) { return cpu_present_fps(); }
