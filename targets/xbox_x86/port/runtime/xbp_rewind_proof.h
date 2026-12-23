/* Scheduler validation: compare restored pixels and both forward branches.
 * Included by xbp_rewind.c to share the real checkpoint and restore path. */
static unsigned test_seconds = 5;

int rw_test_option(const char *arg)
{
    char *end;
    unsigned long start = strtoul(arg, &end, 10);
    if (!start || start > 0x7FFFFFFFu) return 0;
    if (*end == ':') test_seconds = strtoul(end + 1, &end, 10);
    if (*end || (test_seconds != 5 && test_seconds != REWIND_SECONDS)) return 0;
    test_start = start;
    return 1;
}

static void proof(const char *label, char reference[65], int compare)
{
    char digest[65];
    u32 frame = xbp_frame_number();
    if (!rw_shot(frame, label, digest)) xbp_stop("rewind", "frame capture failed", frame);
    port_log("rewind: %s frame=%u sha256=%s pcm_frames=%llu\n", label, frame, digest, rw_pcm_frames());
    if (!compare) memcpy(reference, digest, 65);
    else if (strcmp(reference, digest)) xbp_stop("rewind", "frame hash mismatch", frame);
}

void rw_scheduler(void)
{
    if (xbp_state_work() || rewind_preview_work()) return;
    static char before[65], origin[65];
    unsigned seconds = (unsigned)InterlockedExchange(&request, 0);
    if (seconds && seconds <= used && ring[(first + used - seconds) % RW_SLOTS].state.data) {
        restore(seconds - 1);
        return;
    }
    if (!capture() || !test_start) return;
    unsigned lead = test_seconds == 5 ? 5 : 0;
    if (!phase && test_count == lead) proof("before", before, 0);
    if (++test_count <= lead + test_seconds) return;
    if (phase == 2) {
        proof("resumed", origin, xbp_deterministic_clock);
        port_exit("rewind test complete", 0);
        return;
    }
    proof(phase ? "forward" : "origin", origin, phase && xbp_deterministic_clock);
    if (!xbp_rewind_step_back((int)test_seconds)) xbp_stop("rewind", "insufficient history", used);
    restore((unsigned)InterlockedExchange(&request, 0) - 1);
    proof(phase ? "second" : "restored", before, 1);
    ++phase;
    test_count = lead + 1;
}
