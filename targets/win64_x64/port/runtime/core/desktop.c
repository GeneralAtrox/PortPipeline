/* The same SDL3 window, CPU/GPU presenter, audio device and F6 provider as the other kits. */
#include "fault.h"
#include "pacing.h"
#include "host.h"
#include "native_game.h"
#include "present.h"
#include "present_cpu.h"
#include "rewind.h"
#include "save_state.h"
#include "scene_dump.h"
#include <windows.h>
#include <direct.h>
static Machine guest;
static AudioOut *audio;
static u32 nonzero,shown,last_frame;
static int verify,trace,explore,scripted;
static FILE *pcm_log,*frame_log;
static u64 pcm_length,heard; /* heard: a running hash of the sound. */
static u8 *sequence; static size_t stride; static ULONGLONG begin;
static u32 *pixels,pw,ph;
#include "titles.h"
const PortOptions port_console_options={NULL,0},port_game_options={NULL,0};
const SceneField scene_fields[1]={{0}}; const SceneRule scene_rules[1]={{0}};
const SceneCount scene_counts[1]={{0}};
const char *const scene_task_keys[1]={0};
const u32 scene_field_count=0,scene_task_count=0,scene_rule_count=0,scene_count_count=0,scene_log_every=0;
const char scene_root[]="";
u32 port_vblank_count(void){return guest.d.frames;}
const u8 *console_guest_ptr(u32 a,u32 n){(void)a;(void)n;return NULL;}
void console_scene_extra(struct Json *j){(void)j;}
void console_replay_args(struct Json *j,int after){(void)j;(void)after;}
void console_view(PortView *v){cpu_present_view(v);}
void console_watch(u32 word,u32 tick){(void)word;(void)tick;}
int console_poke(u32 a,u8 v){(void)a;(void)v;return 0;}
int console_lockstep_pad(HostPad *p){(void)p;return 0;}
s32 console_lockstep_timer(s32 t){return t;}
int console_lockstep_time(HostTime *t){(void)t;return 0;}
const PortMenuItem *console_menu_extra(unsigned *n){*n=0;return NULL;}
const PortMenuItem *game_menu_extra(unsigned *n){*n=0;return NULL;}
const PortAction *console_actions(unsigned *n){*n=0;return NULL;}
void console_pads_changed(void){}
int console_check_image(const char *path){(void)path;return 1;}
int console_install(const char *path,const char *work,const char *assets){(void)path;(void)work;(void)assets;return -1;}
int console_present_option(const char *k,const char *v){(void)k;(void)v;return 0;}
void console_present_over(void *target){(void)target;}
void console_present_release(void){}
int console_widens(void){return 0;}
void extra_set_fps(unsigned fps){cpu_present_set_fps(fps);}
unsigned extra_fps(void){return cpu_present_fps();}
int console_capture_rgb(u8 *rgb,u32 w,u32 h)
{
    if(!pixels || (guest.capture_gpu && !guest.capture_gpu(&guest))) return 0;
    for(u32 y=0;y<h;y++) for(u32 x=0;x<w;x++){
        u32 c=pixels[(y*ph/h)*pw+x*pw/w];
        *rgb++=(u8)(c>>16);*rgb++=(u8)(c>>8);*rgb++=(u8)c;
    }
    return 1;
}
int console_capture_bmp(const char *path)
{
    if(!pixels || (guest.capture_gpu && !guest.capture_gpu(&guest))) return 0;
    FILE *f=port_fopen(path,"wb");
    if(!f) return 0;
    u32 bytes=4*pw*ph;
    BITMAPFILEHEADER file={0x4d42,54+bytes,0,0,54};
    BITMAPINFOHEADER info={40,(LONG)pw,-(LONG)ph,1,32,BI_RGB,bytes,0,0,0,0};
    int ok=fwrite(&file,sizeof file,1,f) && fwrite(&info,sizeof info,1,f) && fwrite(pixels,bytes,1,f);
    return !fclose(f) && ok;
}
static const char *identity(void){return program.identity;}
#include "checkpoint.h"
#include "speaker.h"

static int keyboard(int code,int down)
{
    if(code<0 || code==63) return 0; /* F6 belongs to the base. */
    w_event(&guest,(u32)code,down);return 1;
}
static void pump(Machine *m)
{
    PgNativeMouse p={0};
    if(last_frame || !input_kbm_game_mouse(&p)) return; /* A route owns the mouse. */
    m->d.buttons=(p.buttons&1)|((p.buttons&2)<<1)|((p.buttons&4)>>1);
    m->d.wheel+=p.wheel;
    if(mouse_mode==PG_MOUSE_LOOK){m->d.dx+=(int)p.dx;m->d.dy+=(int)p.dy;return;}
    static f32 was[2];
    if(!p.captured || !ph || (was[0]==p.x && was[1]==p.y)) return;
    was[0]=p.x;was[1]=p.y;
    /* From the base's 640x480 middle of the picture to its own pixels. */
    s32 x=(s32)((p.x-320)*(f32)ph/480+(f32)pw/2),y=(s32)(p.y*(f32)ph/480);
    x=x<0?0:x>=(s32)pw?(s32)pw-1:x;y=y<0?0:y>=(s32)ph?(s32)ph-1:y;
    m->d.dx=x-m->d.mouse_x;m->d.dy=y-m->d.mouse_y;
}

/* Guest time advances one frame per present. A long load or stall starts the
   schedule again, because repaying it would run the game fast. */
static void pace(u32 rate)
{
    static LONGLONG epoch,count,freq;
    LARGE_INTEGER v;
    if(!freq){QueryPerformanceFrequency(&v);freq=v.QuadPart;}
    QueryPerformanceCounter(&v);
    if(!count) epoch=v.QuadPart;
    LONGLONG early=epoch+ ++count*freq/rate-v.QuadPart;
    if(early>0) host_sleep_ms((u32)(early*1000/freq));
    else if(!verify && early<-freq/10) count=0;
}

/* Host milliseconds, or those since the process began. */
static double host_ms(int process)
{
    LARGE_INTEGER now,freq;
    if(process){
        FILETIME born,at,x,y;
        GetSystemTimePreciseAsFileTime(&at);
        if(!GetProcessTimes(GetCurrentProcess(),&born,&x,&y,&y)) return 0;
        return (double)((s64)((u64)at.dwHighDateTime<<32|at.dwLowDateTime)-
                        (s64)((u64)born.dwHighDateTime<<32|born.dwLowDateTime))/1e4;
    }
    QueryPerformanceCounter(&now);QueryPerformanceFrequency(&freq);
    return 1000.0*(double)now.QuadPart/(double)freq.QuadPart;
}

static void submit(Machine *m,void *texture)
{
    int vk=m->d.framebuffer!=0;
    pw=vk?m->d.width:320;ph=vk?m->d.height:200;
    pixels=(u32 *)R(vk?m->d.framebuffer:GET(m->d.screen+32,8),4ull*pw*ph);
    /* A PC game draws square pixels in its own shape, unless the player chose one. */
    if(vk && !shown && !verify && !port_shape_chosen()){
        char shape[24];
        snprintf(shape,sizeof shape,"%u:%u",pw,ph);
        gfx_lock();
        gfx_set_aspect(shape);
        gfx_unlock();
    }
    /* The base draws a 4:3 screen in the middle; a wider picture that fits puts the rest beside it. */
    u32 screen=pw;
    if(vk && pw*3>ph*4 && port_widescreen()*4*ph>=2.999f*pw) screen=ph*4/3;
    if(texture && m->dx12_service && (g_scrub_pick_active || g_scrub_replaying || g_scrub_arm_next) &&
       m->capture_gpu && !m->capture_gpu(m)) port_exit("pick capture",3);
    if(texture) cpu_present_post_gpu(texture,pw,ph,pw,ph,m->d.frames,screen);
    else cpu_present_post_wide(pixels,pw,ph,m->d.frames,screen);
    if(!shown){begin=GetTickCount64();port_log("Win64 first frame %.0f ms after the process started\n",host_ms(1));}
    shown++;
    if(!host_headless()) pace(vk?60:35);
}
static void show(Machine *m){submit(m,NULL);}
_Noreturn void port_exit(const char *why,int code)
{
    port_log("Win64 %s (%d)\n",why,code);port_log_flush();
    if(audio) audio_out_close(audio);
    if(guest.before_restore) guest.before_restore(&guest);
    exit(code);
}

/* A named capture from the supplied route. */
static void route_frame(Machine *m)
{
    const char *shot=w_route_play(m);
    char path[48];
    if(!shot) return;
    snprintf(path,sizeof path,"%s.bmp",shot);
    if(!console_capture_bmp(path)) port_exit("route capture",2);
}

/* Exploration only: play the route and log host time, without any gate. */
static void explore_frame(Machine *m)
{
    if(!frame_log) frame_log=fopen("route.csv","wb");
    if(!frame_log) port_exit("route log",3);
    u32 gap_us=0,gaps=audio?audio_out_gaps(audio,&gap_us):0;
    fprintf(frame_log,"%u,%.3f,%llu,%u,%u,%u,%d,%u,%u,%llu\n",m->d.frames,host_ms(0),
            m->d.draws,m->d.slices,nonzero,m->d.ms,audio!=NULL,gaps,gap_us,pcm_length/4);
    if(m->d.frames%32==0) fflush(frame_log);
    route_frame(m);
    if(m->d.frames>=last_frame){fclose(frame_log);m->stopped=1;}
}

/* Opt-in verification evidence only. Compare each frame before accepting
   its replay. Write the large reference sequence outside the timed region. */
static void trace_frame(Machine *m,u32 finish,size_t bytes)
{
    LARGE_INTEGER now,freq;
    QueryPerformanceCounter(&now);QueryPerformanceFrequency(&freq);
    if(!frame_log) frame_log=fopen("frames.csv","wb");
    if(!frame_log) port_exit("frame trace",3);
    u32 frame=m->d.frames;
    fprintf(frame_log,"%u,%u,%lld,%lld,%llu,%u,%llu,%u\n",shown,frame,now.QuadPart,
            freq.QuadPart,pcm_length,nonzero,m->d.draws,m->d.rate);
    if(frame<=finish-35 || frame>finish) return;
    if(frame==finish-34 && shown==frame){
        stride=bytes;
        sequence=calloc(35,stride);
    }
    if(!sequence || stride!=bytes) port_exit("frame size changed",3);
    u8 *reference=sequence+(frame-(finish-34))*stride;
    if(shown==frame) memcpy(reference,pixels,bytes);
    else if(memcmp(reference,pixels,bytes)) port_exit("replay pixel mismatch",4);
}

/* Native input only. Verification never reads a game-specific address. */
static void check_frame(Machine *m)
{
    static void *point;static int wide;
    static u32 *first;
    static size_t size_first;
    static ULONGLONG play_begin;
    static u32 play_audio;
    static u64 play_draws,once;
    static double held,saving; /* Copying the rewind state is timed apart from play. */
    size_t bytes=4ull*pw*ph;
    int vk=m->d.framebuffer!=0;
    u32 frame=m->d.frames;
    /* The OpenGL route uses the guest's menu idle demo. Let it load
       before measuring and avoid the Escape events used by vkQuake. */
    u32 start_frame=m->gl_service?720:150;
    u32 finish=m->gl_service?900:305;
    if(last_frame){
        start_frame=last_frame-180;finish=last_frame;
        route_frame(m);
        if(frame==start_frame && !w_route_has_shots() && !console_capture_bmp("menu.bmp")) port_exit("route capture",2);
        if(frame==finish-90 && !console_capture_bmp("before.bmp")) port_exit("route capture",2);
    }else if(m->gl_service){
        if(frame==180 && !console_capture_bmp("menu.bmp")) port_exit("menu capture",2);
        if(frame==780 && !console_capture_bmp("before.bmp")) port_exit("race capture",2);
    }else{
        if(frame==60 || frame==63) w_event(m,41,frame==60);
        if(frame==85 && !console_capture_bmp("menu.bmp")) port_exit("menu capture",2);
        if(vk && (frame==100 || frame==103)) w_event(m,41,frame==100);
        if(!vk && frame>=90 && frame<=150 && (frame-90)%15<3){
            u32 rem=(frame-90)%15;
            if(rem!=1) w_event(m,40,rem==0);
        }
        if(vk && frame==195 && !console_capture_bmp("before.bmp")) port_exit("movement capture",2);
        if(frame==200 || frame==260) w_event(m,vk?26:82,frame==200);
        if(frame==220 || frame==250) w_event(m,224,frame==220);
    }
    if(trace) trace_frame(m,finish,bytes);
    if(vk && frame==start_frame){play_begin=GetTickCount64();play_audio=nonzero;play_draws=m->d.draws;}
    if(frame==finish-35 && !point){
        double t=host_ms(0);
        point=verify_capture(&wide);
        if(!point) port_exit("rewind capture",3);
        held=saving=host_ms(0)-t;heard=1;
    }
    if(frame==finish){
        if(shown==finish){
            first=malloc(bytes);size_first=bytes;
            if(!first) port_exit("frame allocation",3);
            memcpy(first,pixels,bytes);
            double t=host_ms(0);
            if(!verify_restore(point,wide)) port_exit("rewind load",3);
            held+=host_ms(0)-t;once=heard;heard=1;
            point=NULL;
        }else{
            int mute=SILENT_GAME && !nonzero;
            if(bytes!=size_first || memcmp(first,pixels,bytes) || heard!=once || (nonzero==play_audio && !mute) || !console_capture_bmp("gameplay.bmp"))
                port_exit("rewind, audio or capture failed",4);
            free(first);
            double span=(double)(GetTickCount64()-(vk?play_begin:begin)+1);
            double count=1000.0*(vk?shown-start_frame:shown-1),fps=count/(span-held);
            port_log("Win64 gate gameplay_fps=%.3f wall_fps=%.3f (including checkpoint capture and restore)\n",fps,count/span);
            if(trace){
                FILE *seq=fopen("replay.raw","wb");
                if(!seq || fwrite(sequence,stride,35,seq)!=35 || fclose(seq) ||
                   fclose(frame_log) || (pcm_log?fclose(pcm_log):!mute)) port_exit("trace write",3);
                free(sequence);
            }
            FILE *f=fopen("verified.txt","wb");
            if(!f) port_exit("gate report",5);
            fprintf(f,"fps=%.3f with_state_copies=%.3f nonzero=%u rewind=match draws=%llu snapshot_ms=%.1f restore_ms=%.1f%s\n",fps,count/span,
                    nonzero-play_audio,m->d.draws-play_draws,saving,held-saving,mute?" audio=none":"");fclose(f);
            if(fps<30 || (vk && play_draws==m->d.draws)) port_exit("performance gate",5);
            m->stopped=1;
        }
    }
}
static void start(Machine *m)
{
    wchar_t exe[2048],line[4096];
    const WModule *main_image=NULL;
    for(u32 i=0;i<program.nmod;i++) if(!program.modules[i].offset) main_image=program.modules+i;
    if(!main_image) port_exit("missing main image",2);
    const char *name=main_image->name;
    const wchar_t *folder=!_stricmp(name,"factorio.exe")?L"bin\\x64\\":
                          !_stricmp(name,"witcher3.exe")?L"bin\\x64_dx12\\":L"";
    if(swprintf(line,4096,L"G:\\%ls%hs ",folder,name)<0) port_exit("EXE name",2);
    DWORD len=GetModuleFileNameW(NULL,exe,2048);
    if(!len || len>=2048 || !wcsrchr(exe,'\\')) port_exit("EXE path",2);
    *wcsrchr(exe,'\\')=0;
    if(_wchdir(exe)) port_exit("EXE directory",2);
    FILE *f=fopen("image.bin","rb");
    if(!f || !w_load_file(m,&program,f,program.base)) port_exit("image.bin",2);
    fclose(f);
    if(verify || explore){
        last_frame=w_route_load("route.txt");
#if !defined(W64_D3D12) && !defined(W64_D3D11)
        /* The first stages verify with a built-in route when none is supplied. */
        if(!last_frame && (explore || GetFileAttributesA("route.txt")!=INVALID_FILE_ATTRIBUTES))
#else
        if(!last_frame)
#endif
            port_exit("invalid route",2);
    }
    m->steady=last_frame!=0 || verify;
    if(scripted!=1 && !w_save_root(m,host_data_folder())) port_exit("data folder",2);
    f=fopen("guest-args.txt","rb");
    if(f){
        char args[4000]={0};fgets(args,sizeof args,f);fclose(f);
        args[strcspn(args,"\r\n")]=0;
        size_t pos=wcslen(line);
        if(!MultiByteToWideChar(CP_UTF8,0,args,-1,line+pos,(int)(4096-pos))) port_exit("guest args",2);
    }
    w_args(m,line);
#ifdef W64_GL
    m->host_hwnd=host_window_hwnd();
    m->gl_device=g_gfx.dev;
    m->live_gl=!verify && !host_fixed_clock() && !host_headless() &&
        !host_arg("--present-check") && !host_arg("--hash") && !host_arg("--frame-hash");
#endif
    if(!verify && !(m->dx12_service && (trace || host_headless()))) m->post_gpu=submit;
    m->present=show;m->pump=pump;m->output=output;
}
int port_main(int argc,char **argv)
{
    static const SaveStateProvider provider={identity,save,load};
    const char *log="w64.log"; /* A play run names its own. */
    host_set_args(argc,argv);
    for(int i=1;i<argc;i++){
        const char *a=argv[i],*v=i+1<argc?argv[i+1]:NULL;
        int used=input_live_option(a,v);
        if(!used) used=input_option(a,v);
        if(!used) used=cpu_present_option(a,v);
        if(!used) used=save_state_test_option(a,v);
        verify|=!strcmp(a,"--w64-verify");
        if(!strcmp(a,"--w64-imports")) w_import_log=fopen("import-trace.txt","w");
        explore|=!strcmp(a,"--w64-route");trace|=!strcmp(a,"--w64-trace");
        if(!strcmp(a,"--headless") || (!strcmp(a,"--fixed-clock") && v && strcmp(v,"0"))) scripted|=1;
        if(!strcmp(a,"--data-directory")) scripted|=2;
        if(v && !strcmp(a,"--log")) log=v;
        if(used>1) i+=used-1;
    }
    trace&=verify||explore;port_log_open(log);
    host_phangrade_start();port_twin_start(NULL);
    if(port_console.native_w==1280 && !g_gfx.aspect_set) gfx_set_aspect("16:9");
    if(!cpu_present_open()) port_exit("presenter",2);
    host_console_key=keyboard;
    pg_native_mouse_mode(mouse_mode);
    port_options_start(!host_headless());
    save_state_provider(&provider);
    Machine *m=&guest;
    int mt=w_live_option(argc,argv);
    if(mt<0) port_exit("expected --mt-live on|off",2);
    w_watch_faults(m);start(m);
    if(mt && !w_live_open(m,host_sleep_ms)) port_exit("Win64 worker allocation",2);
    w_boot(m);
    while(!m->stopped && m->cpu.rip && !m->cpu.trap){
        int spun;
        u32 used=w_run(m,1024-m->d.slices%1024,&spun);
        if(spun) w_block(m);
        if(m->vk_service || m->gl_service || m->dx_service || m->dx12_service){
            m->d.slices+=used;
            if(m->d.slices%65536==0) w_next_frame(m); /* About one display period. */
            if(m->d.slices%1024==0) w_share(m);
        }
        if(m->posted){
            m->posted=0;if(m->dx12_service) m->d.slices=0;
            if(!m->dx12_service) w_schedule(m,256);
            select_rewind(m);
            u64 generation=m->generation;
            scene_dump_poll(m->d.frames);
            if(m->generation!=generation){if(m->dx12_service) w_catch_up(m);continue;}
            save_state_tick(m->d.frames);
            if(save_state_pending && save_state_poll()){if(m->dx12_service) w_catch_up(m);continue;}
            if(verify) check_frame(m);
            else if(explore) explore_frame(m);
            /* After the frame is dealt with, so that a rewind repeats it. */
            if(m->dx12_service) w_catch_up(m);
        }
    }
    if(!m->cpu.trap && !m->stopped && !m->cpu.rip) w_notify(m,0);
    if(m->cpu.trap) port_log("Win64 trap %u at guest %llx\n",m->cpu.trap-1,m->cpu.rip);
    if(explore) w_waits(m); /* Where every thread stands at the end. */
    if(explore && m->d.frames<last_frame) w_report(m); /* The route ended early. */
    if(m->live) m->live->close(m);
    port_exit("guest stopped",m->cpu.trap?3:m->status);
}
