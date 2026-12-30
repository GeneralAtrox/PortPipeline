/* Only the supervisor runs base history callbacks. At this point even
 * the presenting fiber is parked, after COM has retired its arguments. */
#include <windows.h>
#include "perf.h"
#include "w32_history.h"
#include "base.h"
#include "console.h"
#include "w32_threads.h"
#include "w32_files.h"
#include "rewind.h"
#include "rewind_limits.h"
#include "rewind_preview.h"
#include "scene_dump.h"
#include "frame_capture.h"
#include "frame_diag.h"
#include "scrub_pick.h"
#include "d3d_common/ffp.h"

typedef struct {
    u32 ms,frame,pcm,script;
    u64 samples,observations;
    SessionCursor cursor;
    Image *image;
} Point;
static Point *logbook;
static u32 capacity,last,oldest=1;
static Snapshot boot;
static size_t budget;
static void *supervisor;
u32 w_queued;

void w_park(void)
{
    w_checkpoint_park(supervisor);
}

static void evict(void)
{
    w_drop_image(logbook[oldest].image);
    logbook[oldest++].image=NULL;
}

void w_io_barrier(void)
{
    w_checkpoint_barrier();
    while (oldest<=last) evict();
    w_checkpoint_trim(1,0);
}

Image *w_lookup(u32 target)
{
    return target>=oldest && target<=last ? logbook[target].image : NULL;
}
u32 w_first_point(void) { return oldest; }
u32 w_hash(u32 hash,const void *bytes,u32 size)
{
    const u8 *p=bytes;
    while (size--) hash=(hash^*p++)*16777619u;
    return hash;
}

static u64 now(void) { return w_ms; }

static u32 seek(u32 target,int queue)
{
    if (!target || target<oldest || target>last) return 0;
    return queue ? w_queued=target : target;
}

static int back(int seconds)
{
    if (last<=oldest) return 0;
    u32 n=last-1;
    while (n>oldest && w_ms-logbook[n].ms<(u32)seconds*1000) --n;
    return seek(n,1)!=0;
}

static void usage(RewindUsage *u,unsigned seconds)
{
    (void)seconds;
    u->points=last>=oldest ? last-oldest+1 : 0;
    u->ram=w_image_bytes()+w_checkpoint_bytes()+boot.capacity+capacity*sizeof *logbook;
    u->estimated_ram=budget+boot.capacity+capacity*sizeof *logbook;
}

static const ConsoleRewindOps ops={NULL,NULL,NULL,NULL,back,seek,now,usage,w_io_barrier};

/* A boot replay can outlast the five seconds after which Windows greys out
 * a window. Looking at the queue shows life, and takes nothing from it. */
static void attend(void)
{
    MSG msg;
    if (!w_headless) PeekMessageW(&msg,NULL,0,0,PM_NOREMOVE);
}

static void restart(void)
{
    w_machine(&boot,1);
    w_replay_reset(0); w_io_reset(0); w_clock_reset(0);
    w_replaying=1;
    w_threads();
}

#include "w32_route_timing.h"

static void record(void)
{
    if (w_frames>=capacity) {
        capacity=w_frames+1024;
        logbook=realloc(logbook,sizeof *logbook*capacity);
        if (!logbook) w_fail("history allocation",capacity);
    }
    Point *p=logbook+w_frames;
    p->image=rewind_enabled() ? w_save_image(w_lookup(last)) : NULL;
    last=w_frames;
    p->ms=w_ms; p->frame=w_picture(); p->pcm=w_pcm_hash; p->samples=w_samples;
    p->observations=w_clock_position();
    p->script=w_script;
    session_cursor(&p->cursor);
    /* A checkpoint waits until most of what a load wrote was copied ahead. */
    static int due;
    if (!(last%60)) due=1;
    if (p->image && due && w_checkpoint_settled()) {
        w_checkpoint_record(oldest,budget/2);
        due=0;
    } else if (p->image) w_checkpoint_ready(due ? 0 : 60-last%60);
    while (oldest<last && (w_ms-logbook[oldest].ms>rewind_seconds()*1000u ||
                          w_image_bytes()+w_checkpoint_bytes()>budget+w_checkpoint_base() || !logbook[oldest].image)) evict();
}

static void verify(void)
{
    Point *p=w_frames && w_frames<=last ? logbook+w_frames : NULL;
    if (!p) w_fail("replay range",w_frames);
    if (p->observations!=w_clock_position() || p->frame!=w_picture() || p->ms!=w_ms || p->pcm!=w_pcm_hash || p->samples!=w_samples)
        w_fail("frame/PCM replay mismatch",w_frames);
}

/* Rebuild draw provenance on demand only. The normal history stores pixels,
 * never per-draw geometry. Boot replay reads the file, clock and input tapes,
 * without resuming or disposing the parked live fibers. */
static int historical_pick(u32 target)
{
    Snapshot live={0};
    u64 epoch=w_fiber_epoch;
    u32 mask=w_worker_mask;
    if (!ff_park(0)) return 0;
    w_machine(&live,0);
    w_media_park(1);
    w_clock_park(0);
    w_jumps_park(0);
    scrub_pick_close();
    restart();
    do {
        g_scrub_arm_next=w_frames+1==target;
        SwitchToFiber(w_thread->fiber);
        attend();
    } while (w_frames<target);
    int ok=w_frames==target && !g_scrub_arm_next && scrub_pick_has_frame() &&
        w_picture()==logbook[target].frame && w_pcm_hash==logbook[target].pcm &&
        w_ms==logbook[target].ms && w_samples==logbook[target].samples;
    if (ok && w_gpu_pending() && w_lookup(target)) w_expand(w_lookup(target));
    w_dispose_threads();
    w_media_park(0);
    w_machine(&live,1);
    w_fiber_epoch=epoch;
    w_worker_mask=mask;
    w_jumps_park(1);
    w_replaying=0;
    w_clock_park(1);
    ff_park(1);
    free(live.bytes);
    if (!ok) scrub_pick_fail("historical GPU replay mismatch");
    return ok;
}

static void commit(void)
{
    verify();
    Image *image=w_lookup(w_frames);
    if (image) {
        w_expand(image);
        if (w_cached.width!=w_display.width || w_cached.height!=w_display.height ||
            memcmp(w_cached.pixels,w_display.pixels,w_display.width*w_display.height*4))
            w_fail("commit pixels",w_frames);
    }
    while (last>w_frames) {
        w_drop_image(logbook[last].image);
        logbook[last--].image=NULL;
    }
    w_checkpoint_trim(oldest,last);
    w_io_reset(1); w_replay_reset(1);
    w_files_resume();
    w_registry_commit();
    session_truncate(&logbook[last].cursor);
    frame_diag_truncate(last);
    w_input_reset();
    w_script=logbook[last].script;
    w_queued=0; w_replaying=0;
    w_clock_reset(1);
    fprintf(stderr,"rewind committed frame=%u %s=%08x audio=%08x samples=%llu\n",
            last,host_fixed_clock() || w_trace ? "xrgb" : "indexed",w_picture(),w_pcm_hash,w_samples);
}

/* Mark the first scene, then the ends of uninterrupted play, before any rewind work. */
static u32 stage;
static int route_frame(const u32 marks[3])
{
    static u32 first;
    static u64 begin,pcm;
    if (stage>=3 || (marks[stage] ? w_frames!=marks[stage] : !w_route_mark)) return 0;
    w_route_mark=0;
    if (!stage) {
        if (!console_capture_bmp("route_first.bmp")) w_fail("first capture",w_frames);
        fprintf(stderr,"route first=%u\n",w_frames);
        ++stage;
        if (marks[1]!=w_frames) return 0;
    }
    if (stage==1) {
        first=w_frames;
        pcm=w_nonzero_samples;
        w_audio_report();
        begin=host_ticks(1000000);
        ++stage;
        return 0;
    }
    u64 elapsed=host_ticks(1000000)-begin;
    w_audio_report();
    if (!console_capture_bmp("route_last.bmp")) w_fail("last capture",w_frames);
    fprintf(stderr,"route begin=%u end=%u elapsed_us=%llu nonzero=%llu\n",
            first,w_frames,elapsed,w_nonzero_samples-pcm);
    if (timing.n) { timing_line("frame",timing.frame); timing_line("history",timing.history); }
    ++stage;
    return 1;
}

#include "w32_probe.h"

/* Exercise the same parked callbacks without opening a window. */
static void proof(u32 start,u32 target)
{
    static int done;
    if (!done && w_frames==start) {
        if (!console_scrub_ops->preview_begin() || !console_scrub_ops->preview_seek(target))
            w_fail("preview refused",target);
        if (w_has_d3d_common && g_gfx.dev) {
            if (!historical_pick(target)) w_fail("historical draw IDs",target);
            if (host_arg("--verify-route")) probe_history();
            fprintf(stderr,"historical GPU pick frame=%u\n",target);
        }
        if (port_vblank_count()!=target || w_frames!=start || w_replaying ||
            (host_fixed_clock() && w_hash(2166136261u,w_cached.pixels,w_cached.width*w_cached.height*4)!=logbook[target].frame))
            w_fail("preview pixels",target);
        if (!console_scrub_ops->preview_seek(start) ||
            memcmp(w_cached.pixels,w_display.pixels,w_display.width*w_display.height*4) ||
            !console_scrub_ops->preview_seek(target)) w_fail("preview step",target);
        console_scrub_ops->preview_end(0);
        verify();
        if (w_frames!=start) w_fail("cancel",w_frames);
        fprintf(stderr,"preview cancelled frame=%u %s=%08x audio=%08x\n",
                start,host_fixed_clock() || w_trace ? "xrgb" : "indexed",w_picture(),w_pcm_hash);
        if (!console_rewind_ops->seek(target,1)) w_fail("commit refused",target);
        done=1;
    }
}

u32 w_stop;

void w_run(void)
{
    u32 start=0,target=0,marks[3]={0};
    const char *limit=host_arg("--stop-frame");
    u32 stop=limit ? strtoul(limit,NULL,10) : 0;
    const char *test=host_arg("--history-test");
    if (test && (sscanf_s(test,"%u,%u",&start,&target)!=2 || !target || target>=start))
        w_fail("history-test expects start,target",0);
    const char *route=host_arg("--verify-route");
    if (route) {
        if (test || w_playback || stop) w_fail("conflicting route options",0);
        if (!strcmp(route,"live")) {
            if (w_headless || !input_live()) w_fail("route requires live input",0);
        } else if (sscanf_s(route,"%u,%u,%u",marks,marks+1,marks+2)!=3 ||
                   !marks[0] || marks[0]>marks[1] || marks[1]>=marks[2])
            w_fail("route expects live or first,begin,end",0);
    }
    if (test || route) rewind_option("--rewind-seconds","60");
    supervisor=ConvertThreadToFiberEx(NULL,FIBER_FLAG_FLOAT_SWITCH);
    if (!supervisor) w_fail("supervisor fiber",0);
    console_rewind_ops=&ops; console_scrub_ops=&w_scrub_ops;
    budget=rewind_budget();
    w_registry_load();
    w_machine(&boot,0);
    w_clock_resume();
    w_threads();
    perf_thread(PERF_GAME); /* every guest thread is a fiber of this one */
    for (;;) {
        SwitchToFiber(w_thread->fiber);
        if (w_replaying) {
            attend();
            verify();
            if (w_frames==w_queued) {
                commit();
                if (route && start) w_finish(0);
            }
            continue;
        }
        w_session_frame();
        u64 begin_history=stage==2 ? host_ticks(1000000) : 0;
        record();
        if (begin_history) timing_frame(begin_history);
        if (w_playback && !session_clock_replay(W_FRAME_AT)) w_finish(0);
        if (w_stop || (stop && w_frames>=stop)) w_finish(0);
        if (!w_headless) {
            u64 begin=w_host_begin();
            scene_dump_poll(w_frames);
            fcap_poll_frame(w_frames);
            w_host_end(begin);
            rewind_preview_work();
            /* The base can advance to a nearby later target without calling
             * preview_seek. Resolve it here too, never resume a guest fiber. */
            while (w_preview) {
                u32 to=rewind_preview_target();
                if (!to || (w_selected!=to && !w_scrub_ops.preview_seek(to)))
                    rewind_preview_fail("indexed frame unavailable");
                else {
                    if (w_has_d3d_common && g_gfx.dev) {
                        if (!historical_pick(to)) rewind_preview_fail("historical draw IDs unavailable");
                    } else
                    {
                        g_scrub_arm_next=1;
                        w_present_pick();
                    }
                    rewind_preview_frame(to);
                }
                rewind_preview_work();
                if (!w_preview && rewind_resuming()) rewind_tick(w_frames);
            }
        }
        if (route && route_frame(marks)) {
            start=w_frames;
            target=start-1;
        }
        if (test || (route && start)) proof(start,target);
        if (w_queued && !w_preview) {
            w_pack_pause();
            /* Boot replay replaces the entire handle table. Drop the host
             * file even when a section held another guest reference, or
             * reopening an exclusive archive at commit fails. */
            for (u32 i=1;i<512;++i) {
                if (handles[i].type!=W_FILE && handles[i].type!=W_FIND) continue;
                handles[i].refs=1;
                w_close(i+256);
            }
            if (w_checkpoint_seek(w_queued)) {
                verify();
                if (w_frames==w_queued) {
                    commit();
                    if (route && start) w_finish(0);
                }
                continue;
            }
            w_checkpoint_trim(1,0);
            w_dispose_threads();
            w_jumps_park(-1);
            restart();
        }
    }
}
