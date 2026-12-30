#include <windows.h>
#include <errno.h>
#include "w32_history.h"
#include "w32_windows.h"
#include "present_cpu.h"
#include "play_stats.h"
#include "host.h"
#include "console.h"
#include "scrub_pick.h"
#include "port_addon.h"
#include "rewind.h"

const char *w_install_key;
const char *w_tail="";
int w_headless,w_trace,w_trace_calls,w_first;

void w_finish(u32 status)
{
    const char *bmp=host_arg("--capture-bmp");
    if (!status && bmp && !console_capture_bmp(bmp)) w_fail("capture failed",w_frames);
    /* Test the last frame once at headless shutdown if every Present
     * was asynchronous and the nonblank exit status is still unknown. */
    if (!status && w_headless && !w_nonblank) w_resolve_display();
    /* Explicit exports must fail visibly even when the guest exited cleanly. */
    const char *record=host_arg("--record");
    if (record && strcmp(record,"on") && strcmp(record,"off") && !w_playback &&
        !session_write(record,"win32\n")) {
        fprintf(stderr,"cannot write the recording %s\n",record);
        if (!status) status=5;
    }
    w_audio_report();
    w_drop_cursor(); w_pack_close();
    if (!w_headless || host_arg("--perf-sample")) play_stats_report();
    if (w_headless && !host_fixed_clock()) fprintf(stderr,"headless wall clock\n");
    fprintf(stderr,"nonzero_samples=%llu\n",w_nonzero_samples);
    fprintf(stderr,"pcm=%08x\nsamples=%llu\n",w_pcm_hash,w_samples);
    fprintf(stderr,"W32 exit=%u frames=%u nonblank=%u ms=%u hook_count=0\n",status,w_frames,w_nonblank,w_ms);
    exit(status ? (int)status : w_headless && !w_nonblank ? 4 : 0);
}

#ifdef W32_PC_PROFILE
#include "setup/w32_setup.h"
#else
static const char *asset_path(const char *option,const char *leaf,char *path)
{
    const char *value=option ? host_arg(option) : NULL;
    if (value) return value;
    DWORD n=GetModuleFileNameA(NULL,path,MAX_PATH);
    if (!n || n>=MAX_PATH) w_fail("runner path",n);
    char *slash=strrchr(path,'\\');
    if (!slash || (size_t)(slash+1-path)+strlen(leaf)>=MAX_PATH) w_fail("asset path",n);
    strcpy_s(slash+1,MAX_PATH-(size_t)(slash+1-path),leaf);
    return path;
}

/* The base keeps a player's saves in its data folder and moves an older build's
 * saves folder there at launch. Any other default loses them on the next start. */
static const char *save_path(char *path)
{
    const char *value=host_arg("--save"),*data=host_data_folder();
    if (!value) value=host_arg("--save-dir");
    if (value) return value;
    if (snprintf(path,MAX_PATH,"%s\\saves",data)>=MAX_PATH) w_fail("save path",0);
    CreateDirectoryA(data,NULL);
    return path;
}

/* An unsigned bundle can supply a single guest command line. It never
 * contributes host flags and an explicit --guest-args always wins. */
static int guest_defaults(void)
{
    char path[MAX_PATH];
    static char line[32003];
    FILE *f=NULL;
    errno_t err=fopen_s(&f,asset_path(NULL,"guest-args.txt",path),"rb");
    if (err) return err==ENOENT;
    size_t n=fread(line,1,sizeof line,f);
    int ok=!ferror(f) && n<sizeof line;
    fclose(f);
    if (!ok) return 0;
    if (n && line[n-1]=='\n') --n;
    if (n && line[n-1]=='\r') --n;
    if (n>32000 || memchr(line,0,n) || memchr(line,'\r',n) || memchr(line,'\n',n)) return 0;
    line[n]=0;
    w_tail=line;
    return 1;
}

#endif

int port_main(int argc,char **argv)
{
    host_set_args(argc,argv);
    w_crash_init();
#ifdef W32_PC_PROFILE
    PcPlay play;
    if (!pc_play(&play)) return 2;
    const char *image=play.image,*media=play.media,*save=play.save;
    const char *disc=play.label ? play.disc : NULL,*label=play.label;
    w_install_key=pc_profile.key;
    w_tail=pc_profile.tail;
    int fixed=0,wall=0;
#else
    char paths[3][MAX_PATH];
    const char *image=asset_path("--image","image.bin",paths[0]);
    const char *media=asset_path("--media","media",paths[1]);
    const char *save=save_path(paths[2]);
    const char *disc=NULL,*label=NULL;
    int fixed=0,wall=0,explicit_tail=0;
#endif
    const char *addons=host_arg("--addons"),*budget=host_arg("--budget-ms");
    if (!image || !media || !save || (addons && strcmp(addons,"off"))) return 2;
    for (int i=1;i<argc;++i) {
        const char *v=i+1<argc ? argv[i+1] : NULL;
#ifdef W32_PC_PROFILE
        if (!strcmp(argv[i],"--install-key") || !strcmp(argv[i],"--guest-args")) { ++i; continue; }
#else
        if (!strcmp(argv[i],"--cdrom") || !strcmp(argv[i],"--cdrom-label")) {
            if (!v || !*v || !strncmp(v,"--",2)) return 2;
            if (!strcmp(argv[i],"--cdrom")) disc=v; else label=v;
            ++i; continue;
        }
        if (v && !strcmp(argv[i],"--install-key")) { w_install_key=v; ++i; continue; }
        if (!strcmp(argv[i],"--guest-args")) {
            if (!v || strlen(v)>32000) return 2;
            w_tail=v; explicit_tail=1; ++i; continue;
        }
#endif
        if (!strcmp(argv[i],"--game-size")) {
            if (!w_game_size(v)) return 2;
            ++i; continue;
        }
        /* Base defaults to live devices unless scripted or explicitly overridden. */
        input_live_option(argv[i],v);
        cpu_present_option(argv[i],v);
        play_stats_option(argv[i],v);
        if (w_has_d3d_common && v) scrub_pick_option(argv[i],v);
        if (!strcmp(argv[i],"--fixed-clock")) fixed=!v || strcmp(v,"0")!=0;
        if (v && !strcmp(argv[i],"--log")) port_log_open(v);
        if (!strcmp(argv[i],"--record")) {
            if (!v || !*v || !strncmp(v,"--",2)) return 2;
            session_option(argv[i],v);
            ++i; continue;
        }
        if (!strcmp(argv[i],"--replay")) {
            if (!v || !session_option(argv[i],v) || !session_replaying() ||
                !session_marked("w32clock1") || !session_clock_replay(W_FRAME_AT)) {
                fprintf(stderr,"Replay requires a Win32 recording with guest clock and inputs.\n");
                return 2;
            }
            w_playback=1;
        }
        if (v) rewind_option(argv[i],v);
        if (!strcmp(argv[i],"--input") && v) input_option(argv[i],v);
        if (!strcmp(argv[i],"--wall-clock")) wall=1;
        if (!strcmp(argv[i],"--headless")) w_headless=1;
        if (!strcmp(argv[i],"--first-frame")) w_first=1;
        if (!strcmp(argv[i],"--trace")) w_trace=w_trace_calls=1;
        /* Route evidence needs imports, media and frame hashes. Full call
         * tracing also forces precise dispatch for every direct CALL. */
        if (!strcmp(argv[i],"--trace-route")) w_trace=1;
    }
#ifndef W32_PC_PROFILE
    if (!explicit_tail && !guest_defaults()) {
        fprintf(stderr,"Cannot read a single guest command line from guest-args.txt\n");
        return 2;
    }
#endif
    if (!w_headless) w_budget=UINT32_MAX;
    if (budget) w_budget=strtoul(budget,NULL,10);
    port_addons_option("--addons","off");
    port_addons_init(0);
    host_set_fixed_clock((w_headless && !wall) || fixed || w_playback);
    if (!host_fixed_clock() || w_playback) session_mark("w32clock1");
    w_start_date();
    w_clock_eager();
    if ((w_has_d3d9 || w_has_d3d7) && !host_fixed_clock() && !w_trace) session_mark("w32gpu1");
    if (w_has_gl && !host_fixed_clock() && !w_trace && !host_arg("--capture-bmp")) session_mark("w32dib1");
    if (w_has_d3d_common) {
        /* Cache outside the guest tree. Installed runners may be read-only. */
        char cache[MAX_PATH];
        if (!GetEnvironmentVariableA("W32_DXBC_CACHE",NULL,0)) {
#ifdef W32_PC_PROFILE
            if (pc_join(cache,host_data_folder(),"shader-cache"))
                SetEnvironmentVariableA("W32_DXBC_CACHE",cache);
#else
            SetEnvironmentVariableA("W32_DXBC_CACHE",asset_path(NULL,"shader-cache",cache));
#endif
        }
    }
    w_roots(media,save,disc,label);
    char asset[1024];
    if (snprintf(asset,sizeof asset,"%s/%s",media,w_exe)>=(int)sizeof asset || console_check_image(asset))
        w_fail("media executable digest",0);
    w_load(image,media);
    w_input_init();
    if (!w_headless && !cpu_present_open()) return 2;
    if (!w_has_d3d_common && !w_headless && !host_fixed_clock()) cpu_present_thread_start(1);
    fprintf(stderr,"W32 entry %08x sha256=%s\n",w_entry,w_sha);
    w_run();
}
