#include "n64_gbi.h"
#include "console.h"
#include "region_guard.h"
#include "scene_json.h"
#include "scene_dump.h"
#include "n64_audio.h"
#include "present.h"
#include "native_game.h"
#include "cart.h"

const PortConsole port_console={"n64","Nintendo 64",CART_TITLE,"N64 Wave 1",320,240,60,
    PORT_CONSOLE_FPSCAP|PORT_CONSOLE_ONLINE|PORT_CONSOLE_FCAP|PORT_CONSOLE_SPEED|PORT_CONSOLE_STEP_SAFE,30,NULL};
const PortOptions port_game_options={0},port_console_options={0};
const SceneField scene_fields[1]={0};
const SceneCount scene_counts[1]={0};
const SceneRule scene_rules[1]={0};
const char *const scene_task_keys[1]={0};
const u32 scene_field_count=0,scene_count_count=0,scene_rule_count=0,scene_task_count=0,scene_log_every=0;
const char scene_root[]=".";
static unsigned fps=60;
extern int between;

u32 port_vblank_count(void) { return m.vi; }
int port_extra_drawing(void) { return between; }
int console_widens(void) { return 1; }
int extra_interp(void) { return interpolate; }
void extra_set_fps(unsigned value) { fps=value; }
unsigned extra_fps(void) { return fps; }
const u8 *console_guest_ptr(u32 addr,u32 n) { return span(addr,n); }
int console_poke(u32 addr,u8 value) {
    u8 *p=span(addr,1);
    if (p) *p=value;
    return p!=NULL;
}
void console_watch(u32 addr,u32 tick) { (void)addr; (void)tick; }
void console_scene_extra(Json *j) {
    json_f(j,",\n    \"n64\":{\"pc\":%u,\"gfx\":%u,\"audio\":%u,\"fallback\":%llu}",
           m.cpu.pc,m.gfx,m.audio,fallback);
}
static void telemetry(ConsoleTelemetry *t,Json *x) {
    static u32 last;
    t->underruns=audio_gaps();
    json_f(x,",\"rsp\":{\"gfx\":%u,\"audio\":%u,\"gfx_new\":%u},\"rdp\":{\"vertices\":%u,\"texels\":%u},\"cpu\":{\"interpreted\":%llu}",
           m.gfx,m.audio,m.gfx-last,frame.count,frame.used,fallback);
    last=m.gfx;
}
void telemetry_begin(void) { console_telemetry=telemetry; }
void console_replay_args(Json *j,int after) {
    if (after) return;
    if (host_arg("--disc")) scene_carry(j,"--disc",1);
    else json_put(j," --disc cart.z64");
}
int console_capture_bmp(const char *path) { return pg_native_capture_bmp(path); }
void console_view(PortView *v) {
    *v=(PortView){g_gfx.out_w,g_gfx.out_h,g_gfx.frame_w,g_gfx.frame_h,
                  g_gfx.headless,g_gfx.warp,interpolate,(float)gfx_presented_fps()};
}
int console_lockstep_pad(HostPad *pad) { (void)pad; return 0; }
int console_lockstep_time(HostTime *t) { (void)t; return 0; }
s32 console_lockstep_timer(s32 t) { return t; }
const PortMenuItem *console_menu_extra(unsigned *n) { *n=0; return NULL; }
const PortMenuItem *game_menu_extra(unsigned *n) { *n=0; return NULL; }
void console_pads_changed(void) {}
const PortAction *console_actions(unsigned *n) {
    static const PortAction actions[]={
        {"A","A"},{"B","B"},{"Z","LT"},{"START","START"},
        {"UP","UP"},{"DOWN","DOWN"},{"LEFT","LEFT"},{"RIGHT","RIGHT"},
        {"L","LB"},{"R","RB"},{"CUP","RSUP"},{"CDOWN","RSDOWN"},
        {"CLEFT","RSLEFT"},{"CRIGHT","RSRIGHT"}
    };
    *n=sizeof(actions)/sizeof(*actions);
    return actions;
}
u32 read_pads(u32 local[4]) {
    HostPad pads[HOST_PADS]={0};
    u32 connected=(host_pads_read(pads)&15)|1;
    for (u32 i=0;i<4;i++) {
        u32 a=host_actions(pads+i),b=0;
        for (u32 j=0;j<14;j++) if (a&(1u<<j)) b|=1u<<(j<8?31-j:29-j);
        local[i]=b|((u32)(u8)(pads[i].x*80/128)<<8)|(u8)(-pads[i].y*80/128);
        if (!g_gfx.headless && (m.motor&(1u<<i))) host_pad_rumble(i,65535,35);
    }
    return connected;
}
int console_present_option(const char *arg,const char *v) {
    if (v && !strcmp(arg,"--msaa")) {
        msaa=atoi(v);
        if (msaa!=2 && msaa!=4 && msaa!=8) msaa=1;
        return 2;
    }
    return 0;
}
void console_present_over(void *back) { (void)back; }
void console_present_release(void) { rdp_release(); }
int n64_verify_cart(const u8 *data,u32 length) {
    char hash[65],detected[128],supported[128];
    if (!port_sha256_hex(data,length,hash)) return port_media_fail(1,"Cannot hash the cartridge.");
    if (!strcmp(hash,CART_SHA256_HEX)) return 0;
    port_desc_n64_hdr(data,length,detected,sizeof detected);
    snprintf(supported,sizeof supported,"%s revision %u (SHA-256 %.16s...)",CART_ID,CART_REV,CART_SHA256_HEX);
    port_log("media: cartridge SHA-256 %s\n",hash);
    return port_media_mismatch(detected,supported);
}
int console_check_image(const char *path) {
    u8 *data=NULL;
    u32 length;
    int code=n64_load_cart(path,&data,&length);
    free(data);
    return code;
}
int n64_find_image(const char *dir,char *out,size_t cap) {
    int n=snprintf(out,cap,"%s/cart.z64",dir);
    return n>0 && (size_t)n<cap; /* boot reports the exact error for this path */
}
int console_install(const char *image,const char *work,const char *assets) {
    if (!image) {
        char file[1024];
        snprintf(file,sizeof(file),"%s/cart.z64",assets);
        return console_check_image(file);
    }
    int status=console_check_image(image);
    if (status) return status;
    char path[1024];
    snprintf(path,sizeof(path),"%s/assets",work);
    port_create_directory(path,NULL);
    snprintf(path,sizeof(path),"%s/assets/cart.z64",work);
    return port_copy_file(image,path,FALSE)?port_install_record(work,"assets"):1;
}
