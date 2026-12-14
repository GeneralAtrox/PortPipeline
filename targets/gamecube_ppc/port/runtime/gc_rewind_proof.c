/* --gc-rewind-test 1950->1800 runs the same 150 XFB interval three
 * times with the deterministic guest work clock. Prefix live: to exercise
 * the normal wall clock and device instead, comparing just the restore. */
#include <stdlib.h>
#include "rewind_limits.h"
#include "gc_rewind_internal.h"
#include "gc_gx_fcap.h"
#include "session.h"
#include "save_state.h"
#if __has_include("rewind.h")
#include "rewind.h"
#endif

int gc_rewind_test_clock, gc_rewind_live_test;
static u32 s_from, s_to, s_pass;
enum { PROOF_FRAMES = REWIND_LONGEST * 30 + 1 };
static char s_pixels[PROOF_FRAMES][65], s_mem[2][65], s_aram[2][65];
static int s_pending, s_slot;
static u64 s_audio[PROOF_FRAMES];
#if __has_include("rewind.h")
static u32 s_reads;

static int same_recording(const char *path)
{
    char first[700];
    FILE *a = NULL, *b = NULL;
    sprintf_s(first, sizeof first, "%s.0.ptrec", port_log_path());
    int ok = !fopen_s(&a, first, "rb") && !fopen_s(&b, path, "rb");
    while (ok) {
        u8 x[4096], y[4096];
        size_t n = fread(x, 1, sizeof x, a);
        ok = fread(y, 1, sizeof y, b) == n && !memcmp(x, y, n) && !ferror(a) && !ferror(b);
        if (n < sizeof x) break;
    }
    if (a) fclose(a);
    if (b) fclose(b);
    return ok;
}

#endif

int gc_rewind_option(const char *value)
{
    if (!strncmp(value, "slot:", 5)) {
        s_slot = gc_state_test = 1;
        value += 5;
    }
    int live = !strncmp(value, "live:", 5);
    char extra;
    int n = sscanf_s(value + (live ? 5 : 0), "%u->%u%c", &s_from, &s_to, &extra, 1u);
    if (n == 1 && s_from > 150) s_to = s_from - 150;
    else if (n != 2) return -1;
    if (!s_to || s_to >= s_from || s_from - s_to >= PROOF_FRAMES || s_to % 30 || s_from % 30) return -1;
#if __has_include("rewind.h")
    /* Opt into this run only. A manual slot proof also works with rewind off. */
    if (!s_slot && !rewind_enabled()) rewind_option("--rewind-seconds", "60");
#endif
    gc_rewind_live_test = live;
    gc_rewind_test_clock = !live;
    return 1;
}

static void memory(u32 frame, int end)
{
    char mem[65], aram[65];
    if (!gx_sha256(gc_mem1, GC_MEM1_SIZE, mem) || !gx_sha256(gc_aram, GC_ARAM_SIZE, aram))
        gc_stop("rewind", "cannot hash guest RAM", frame);
    if (!s_pass) {
        memcpy(s_mem[end], mem, sizeof mem);
        memcpy(s_aram[end], aram, sizeof aram);
    }
    port_log("gc proof: pass=%u frame=%u MEM1=%s ARAM=%s\n", s_pass, frame, mem, aram);
    if (strcmp(s_mem[end], mem) || strcmp(s_aram[end], aram)) gc_stop("rewind", "guest RAM mismatch", frame);
}

void gc_rewind_proof(int restored)
{
    u32 frame = gc_frame_number();
    if (!s_from) return;
    if (s_pending && !restored) gc_stop("rewind", "did not restore", frame);
    if (restored) {
        if (frame != s_to || !s_pending) gc_stop("rewind", "unexpected frame", frame);
        s_pending = 0;
        s_pass++;
    }
    if (frame < s_to || frame > s_from) return;
    char path[700], hex[65];
    int endpoint = frame == s_to || frame == s_from;
    if (!gc_rewind_test_clock && !endpoint) return;
    sprintf_s(path, sizeof path, "%s.%u-%u.png", port_log_path(), s_pass, frame);
    if (!gx_rewind_image(hex, endpoint ? path : NULL)) gc_stop("rewind", "frame capture failed", frame);
    if (!s_pass) {
        memcpy(s_pixels[frame - s_to], hex, sizeof hex);
        s_audio[frame - s_to] = gc_ai_proof_hash;
    }
    if (gc_rewind_test_clock && s_audio[frame - s_to] != gc_ai_proof_hash)
        gc_stop("rewind", "AI PCM mismatch", frame);
    if ((gc_rewind_test_clock || frame == s_to) && strcmp(hex, s_pixels[frame - s_to]))
        gc_stop("rewind", "RGBA mismatch", frame);
    if (endpoint && (gc_rewind_test_clock || frame == s_to)) memory(frame, frame == s_from);
    if (s_slot && frame == s_to && !s_pass) save_state_key(0);
    if (frame != s_from) return;
    sprintf_s(path, sizeof path, "%s.%u.ptrec", port_log_path(), s_pass);
    if (!session_write(path, "GameCube rewind proof\n")) gc_stop("rewind", "session write failed", frame);
#if __has_include("rewind.h")
    if (!s_pass) s_reads = session_reads();
    else if (gc_rewind_test_clock && (session_reads() != s_reads || !same_recording(path)))
        gc_stop("rewind", "recording mismatch", frame);
#endif
    if (s_pass == 2) {
        port_log("gc proof: PASS %u->%u twice, %u compared frames per pass\n",
                 s_from, s_to, gc_rewind_test_clock ? s_from - s_to + 1 : 1);
        port_exit("rewind proof", 0);
        return;
    }
    s_pending = 1;
    if (s_slot) { save_state_key(1); return; }
#if __has_include("rewind.h")
    /* Exercise the public kit API once and the base's UI path once. */
    if (s_pass == 1) {
        if (s_from - s_to == 150) rewind_request(0);
        else {
            if (rewind_checkpoint(s_to) != s_to) gc_stop("rewind", "scrub target missing", s_to);
            rewind_resume(s_to);
        }
        return;
    }
#endif
    if (!gc_rewind_step_back((int)((s_from - s_to) / 30))) gc_stop("rewind", "request failed", frame);
}
