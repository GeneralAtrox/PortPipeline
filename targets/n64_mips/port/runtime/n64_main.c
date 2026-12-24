#include "n64_gbi.h"
#include "n64_audio.h"
#include "audio_stems.h"
#include "present.h"
#include "host.h"
#include "n64_state.h"
#include "rewind.h"
#include "session.h"
#include "cart.h"
#include "scene_dump.h"
#include "mod_support.h"
#include "play_stats.h"
#include "save_state.h"
#include "frame_capture.h"
#include "game_log.h"

void measure_start(void);
void measure_end(void);
void measure_report(void);
void gbi_finish(void);
u32 read_pads(u32 pads[4]);
int screenshot(const char *path);
int reference_png(const char *path,u32 w,u32 h);
static const char *save_path;
static char save[1024]="n64";
static u32 capture_vi,dump_vi;
static const char *dump_path;
static const char *capture_path;
static struct { u32 at; const char *path; } shots[32];
enum { MAX_INPUTS=512 };
static struct { u32 start,end,pad; } input[MAX_INPUTS];
static int nshots,ninputs,failed;

static int round_trip(void) {
    u64 baseline=machine_hash(),old_static=translated,old_fallback=fallback;
    size_t full,delta;
    void *before=snapshot(&full);
    if (!before) return 0;
    quiet_step=1;
    int ok=run_to(m.vi+8);
    void *after=snapshot(&delta);
    u64 expected=machine_hash();
    ok=ok && after && expected!=baseline && restore_snapshot(before) && baseline==machine_hash();
    if (ok) ok=run_to(m.vi+8) && machine_hash()==expected;
    if (ok) port_log("rewind VI %u: %016llx -> %016llx, exact replay, bytes %zu + %zu\n",
                     m.vi-8,baseline,expected,full,delta);
    ok=restore_snapshot(before) && ok;
    quiet_step=0;
    translated=old_static; fallback=old_fallback;
    release_snapshot(after);
    release_snapshot(before);
    return ok;
}


#ifdef DP_QA_BOUNDARY
/* Gate 5B: move the host's clock and jitter its schedule. Neither may reach the guest, so the state hash at
 * the end must match an unperturbed run's. */
static int qa_perturbed;
static void qa_start(void) {
    const char *v=getenv("DP_BOUNDARY_PERTURB");
    qa_perturbed=v && !strcmp(v,"clock");
    if (!qa_perturbed) return;
    *host_virt_ptr()+=17ull*VIRT_HZ;
    port_log("QA boundary: clock +17 seconds, host schedule jitter\n");
}
static void qa_tick(void) { if (qa_perturbed && m.vi%37==0) host_sleep_ms(1+(m.vi/37)%3); }
static void qa_state(void) { port_log("QA state: %016llx VI %u\n",machine_hash(),m.vi); }
#else
static void qa_start(void) {}
static void qa_tick(void) {}
static void qa_state(void) {}
#endif

void port_exit(const char *why,int code) {
    port_log("%s\n",why);
    qa_state();
    if (save_path && net_local_save() && !save_flush(save_path)) code=1;
    audio_close();
    game_log_end(why,code,code!=0); /* a scene dump being packed is finished first */
    port_log_flush();
    host_stopped(why,code,HOST_STOPPED_AUTO);
    exit(code);
}
void n64_vi(void) {
    if (quiet_step) return;
    if (m.vi%300==0) port_log("VI %u PC %08x pi=%u si=%u gfx=%u audio=%u\n",
        m.vi,m.cpu.pc,m.pi_count,m.si_count,m.gfx,m.audio);
}

static void take_shots(void) {
    for (int i=0;i<nshots;i++) if (shots[i].at==m.vi) {
        if (!screenshot(shots[i].path)) failed=1;
    }
}
void before_graphics(u32 data,u32 size) {
    if (!quiet_step) { task_at=data; task_size=size; }
    if (capture_path && m.vi>=capture_vi && !quiet_step) {
        capture_task(capture_path,data,size);
        capture_path=NULL;
    }
}
int port_main(int argc,char **argv) {
    const char *disc="cart.z64",*replay=NULL,*out="replay.png",*trace=NULL,*ref=NULL;
    u32 end=UINT32_MAX,first=0,mem=MAX_RAM/2,check=0,measure=UINT32_MAX;
    u32 ee_size=CART_EEPROM,rumble=CART_RUMBLE;
    f3dex=CART_F3DEX;
    nead=CART_NEAD;
    const char *save_dir=NULL;
    int recover_v1=0;
    save_path=save;
    const char *wav=NULL;
    host_set_args(argc,argv);
    telemetry_begin();
    if (!MOD_REGISTER()) return 2;
    stems_init();
    for (int i=1;i<argc;i++) {
        const char *a=argv[i],*v=argv[i+1];
        if (!strcmp(a,"--recover-sm64-v1")) { recover_v1=1; continue; }
        if (!strcmp(a,"--present") && v) {
            interpolate=strcmp(v,"off")!=0 && strcmp(v,"tick")!=0;
            i++;
            continue;
        }
        int n=mod_arg(a,v);
        if (!n) n=port_addons_option(a,v);
        if (!n) n=input_live_option(a,v);
        if (!n) n=gfx_option(a,v);
        if (!n) n=rewind_option(a,v);
        if (!n) n=audio_stems_option(a,v);
        if (n<0) return 2;
        if (!n) n=session_option(a,v);
        if (!n) n=input_option(a,v);
        if (!n) n=save_state_test_option(a,v);
        if (!n) n=scene_dump_option(a,v);
        if (!n) n=play_stats_option(a,v);
        if (!n) n=fcap_option(a,v);
        if (n) { i+=n-1; continue; }
        if (!strcmp(a,"--nead")) { if (!nead) nead=1; continue; }
        if (!strcmp(a,"--f3dex")) { f3dex=1; continue; }
        if (!strcmp(a,"--expansion")) { mem=MAX_RAM; continue; }
        if (!strcmp(a,"--volatile")) { save_path=NULL; continue; }
        if (!v) continue;
        if (!strcmp(a,"--disc")) disc=v;
        else if (!strcmp(a,"--log")) port_log_open(v);
        else if (!strcmp(a,"--save-dir")) save_dir=v;
        else if (!strcmp(a,"--rumble-pak")) rumble=(u32)atoi(v)&15;
        else if (!strcmp(a,"--eeprom")) {
            if (!strcmp(v,"16K")) ee_size=2048;
            else if (!strcmp(v,"4K")) ee_size=512;
            else return 2;
        }
        else if (!strcmp(a,"--frames")) end=(u32)atoi(v);
        else if (!strcmp(a,"--render-from")) first=(u32)atoi(v);
        else if (!strcmp(a,"--rewind-check")) check=(u32)atoi(v);
        else if (!strcmp(a,"--measure-from")) measure=(u32)atoi(v);
        else if (!strcmp(a,"--wav")) wav=v;
        else if (!strcmp(a,"--wav-from")) audio_wav_from=(u32)atoi(v);
        else if (!strcmp(a,"--trace")) trace=v;
        else if (!strcmp(a,"--replay-task")) replay=v;
        else if (!strcmp(a,"--ref")) ref=v;
        else if (!strcmp(a,"--png")) out=v;
        else if (!strcmp(a,"--fps")) extra_set_fps((u32)atoi(v));
        else if (!strcmp(a,"--dump-ram") && strchr(v,',')) {
            dump_vi=(u32)atoi(v); dump_path=strchr(v,',')+1;
        } else if (!strcmp(a,"--capture") && strchr(v,',')) {
            capture_vi=(u32)atoi(v); capture_path=strchr(v,',')+1;
        } else if (!strcmp(a,"--shot") && nshots<32 && strchr(v,',')) {
            shots[nshots].at=(u32)atoi(v); shots[nshots++].path=strchr(v,',')+1;
        } else if (!strcmp(a,"--pad") && ninputs<MAX_INPUTS) {
            if (sscanf(v,"%u-%u:%x",&input[ninputs].start,&input[ninputs].end,&input[ninputs].pad)!=3) return 2;
            ninputs++;
        } else continue;
        i++;
    }
    if (audio_stems_finish()) return 0;
    if (recover_v1) {
        if (!g_gfx.headless) return 2;
        save_path=NULL;
    }
    int media_code=n64_boot(disc,mem);
    if (media_code) return media_code;
    m.ee_size=ee_size;
    m.rumble=rumble;
    /* A recording contains pad reads, not the initial EEPROM. Only load
     * explicitly selected fixtures on replay and never write them back. */
    if (session_replaying() && !save_dir) save_path=NULL;
    if (save_path && save_dir) {
        port_create_directory(save_dir,NULL);
        if (snprintf(save,sizeof(save),"%s/n64",save_dir)>=(int)sizeof(save)) return 2;
    }
    if (save_path) save_load(save_path);
    if (session_replaying()) save_path=NULL;
    install_blocks_cop1();
    if (trace) profile(trace);
    host_set_fixed_clock(g_gfx.headless);
    if (g_gfx.headless || ninputs) input_live_option("--live-input","off");
    port_addons_init(!g_gfx.headless);
    state_register();
    qa_start();
    if (!g_gfx.headless) net_register();
    port_speed_allow(!g_gfx.headless);
    if (!gfx_init()) return 3;
    if (replay) {
        int ok=replay_task(replay) && screenshot(out);
        if (ok && ref) ok=reference_png(ref,g_gfx.frame_w,g_gfx.frame_h);
        gfx_shutdown();
        return !ok;
    }
    /* SM64 pauses AI submission for five VIs at level entry. Allow room
     * for those 83 ms plus host callback granularity and scheduling. */
    audio_open(wav,g_gfx.headless,CART_CRC==0x635a2bffu?150u:0u);
    LARGE_INTEGER start,now,hz;
    QueryPerformanceFrequency(&hz);
    QueryPerformanceCounter(&start);
    while (m.vi<end && !failed) {
        render=m.vi>=first;
        if (check && check==m.vi) {
            if (!round_trip()) { failed=1; break; }
            check=0;
        }
        int timed=m.vi>=measure;
        if (timed) measure_start();
        gbi_finish();
        if (!g_gfx.headless) gfx_pump();
        u32 pads[4],connected=read_pads(pads);
        for (int j=0;j<ninputs;j++)
            if (m.vi>=input[j].start && m.vi<input[j].end) pads[0]=input[j].pad;
        if (g_gfx.headless) {
            memcpy(m.pad,pads,sizeof(pads));
            m.connected=connected;
        } else if (!net_input(pads,connected)) break;
        if (!run_to(m.vi+1)) failed=1;
        gbi_end_vi();
        if (timed) measure_end();
        take_shots();
        if (dump_path && m.vi==dump_vi) {
            FILE *f=fopen(dump_path,"wb");
            if (f) { fwrite(ram,1,m.ram_size,f); fwrite(&m.cpu,sizeof(m.cpu),1,f); fclose(f); }
        }
        if (render) scene_dump_poll(m.vi);
        save_state_tick(m.vi);
        qa_tick();
        if (save_state_pending) {
            int loaded=recover_v1 ? recover_sm64_state() : save_state_poll();
            if (loaded) port_log("restored VI %u\n",m.vi);
            else if (recover_v1) failed=1;
            recover_v1=0;
        }
        if (g_gfx.headless) host_virt_to_tick();
        else if (port_speed()!=PORT_SPEED_FREE) pace_next_rate(46875000u,vi_period(),NULL);
    }
    QueryPerformanceCounter(&now);
    measure_report();
    game_log_end(failed?"the run failed":"the frame limit",failed,failed);
    rewind_shutdown();
    if (!g_gfx.headless) net_close();
    if (check || recover_v1) failed=1;
    u64 elapsed=(u64)((now.QuadPart-start.QuadPart)*1000000/hz.QuadPart);
    audio_close();
    qa_state();
    port_log("VI=%u gfx=%u audio=%u fallback=%llu static=%llu elapsed_us=%llu\n",
             m.vi,m.gfx,m.audio,fallback,translated,elapsed);
    if (save_path && net_local_save() && !save_flush(save_path)) {
        port_log("save write failed for %s\n",save_path);
        failed=1;
    }
    profile(NULL);
    port_addons_shutdown();
    gfx_shutdown();
    return failed;
}
