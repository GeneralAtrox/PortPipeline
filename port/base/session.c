/* The session recording: everything a play run takes from outside the game, from boot, so the run can be replayed
 * exactly (the scene dump, runtime/scene_dump.c, saves it). The game runs one simulation step per vertical blank it
 * waits for, so it sees the same things in the same order if it gets the same inputs:
 *   - player 1's pad, per read (host_pads_read): kept only when it changes;
 *   - players 2..8's pads and whether each is connected, and every player's right stick (session_pad_other): kept
 *     only when they change, so a run only player 1 plays, without the right stick, writes the file it always did;
 *   - the SDK timer (Sy_TimerGetCount), the game's own clock: every value, as zigzag varint deltas;
 *   - the RTC (host_local_time) and the save files read (host_save_read), whole; the sound chip's blanks mixed ahead of
 *     the clock in real-clock play (session_mix_ahead), with the saves as notes; what the machine takes from the real clock;
 *   - a game's play options as it reads them (port_play_option), with the saves as notes too.
 *   --replay FILE   the game gets the recording's values instead, then live ones once it runs out (--live-input on)
 *   --replay-until V  the recording runs out at vertical blank V: resuming a crashed run a little before its end
 *   --record off    disables file export; Gameplay Rewind still needs the streams in memory
 * Replay with --fixed-clock 1 (as fast as the host allows); each pad change must come at its vertical blank: the first that does not is logged.
 * File: "PORTREC1", u32 header length and header text (the version and the arguments), then four sections (pad,
 * timer, RTC, saves), each u32 length and bytes, then u32 pad reads and u32 vertical blanks, then, only when it is not
 * empty, a fifth section the same way: players 2..8 and the right sticks (OtherEntry); then, only when a game took text,
 * its own mouse or menu picks, a sixth, EVENTS (session_events.c: the fifth is then always written, the header has
 * mark=events1); then, only when the machine took values from the real clock, a seventh, CLOCK (session_events.c, mark=clock1).
 * A file without them replays as before: players 2..8 and the right sticks keep what the run gives them. */
#include "save_trace.h"
#include <stdlib.h>
#include <string.h>
#include "base.h"
#include "console.h"
#include "session.h"
#include "qa_trace.h"
#include "netplay.h"
#include "rewind_preview.h"
#include "session_priv.h"
#if __has_include("port_config.h")
#include "port_config.h" /* game.json session_ahead */
#endif
#ifndef PORT_SESSION_AHEAD /* 1 (session_ahead "old"): a game's replays as DP_SESSION_AHEAD=old, below */
#define PORT_SESSION_AHEAD 0
#endif

#define MAX_BYTES (256u << 20) /* recording stops past this much (hours of play) */
typedef struct PadEntry {
    u32 read, vblank, buttons;
    u8 l, r;
    s8 x, y;
} PadEntry;

Buf session_rec[ALL], session_play[ALL]; /* session_priv.h */
int g_session_replay; /* session_priv.h */
int session_disk = 1;
u32 session_play_reads; /* session_priv.h */
static int g_full, g_out_of_step, g_ended;
static u32 g_reads, g_bytes, g_until;
static HostPad g_last, g_play_pad;
static s32 g_timer_last, g_play_timer, g_timer_shift, g_timer_live; /* g_timer_live: the live timer at the replay's last read */
static int g_timer_shifted;

int session_option(const char *arg, const char *value)
{
    if (!strcmp(arg, "--trace-save-io")) {
        if (!save_trace_open(value)) port_log("cannot open --trace-save-io output\n");
        return value ? 2 : 1;
    }
    if (!strcmp(arg, "--record") && value) {
        session_disk = strcmp(value, "off") != 0;
        return 2;
    }
    if (!strcmp(arg, "--replay-until") && value) {
        g_until = (u32)strtoul(value, NULL, 10);
        return 2;
    }
    if (strcmp(arg, "--replay") || !value) return 0;
    g_session_replay = session_load(value);
    return 2;
}

/* Whether the replay still gives the values: off from --replay-until's vertical blank, for the rest of the run. */
static int playing(void)
{
    if (g_session_replay && g_until && port_vblank_count() >= g_until) {
        g_session_replay = 0;
        g_ended = 1;
        port_log("session: the replay ends at vertical blank %u (--replay-until), pad read %u; %s from here\n", g_until,
                 g_reads, input_live() ? "live input" : "no input (--live-input on reads the real pads)");
    }
    return g_session_replay;
}

void session_put(Buf *b, const void *p, u32 n)
{
    if (!session_recording() || g_full || (np_silent() && !session_inputs_deferred())) return;
    if (g_bytes + n > MAX_BYTES) {
        g_full = 1;
        port_log("session: recording stopped at %u MB (vertical blank %u)\n", MAX_BYTES >> 20, port_vblank_count());
        return;
    }
    if (b->n + n > b->cap) {
        u32 cap = b->cap ? b->cap * 2u : 4096u;
        while (cap < b->n + n) cap *= 2u;
        u8 *q = (u8 *)realloc(b->p, cap);
        if (!q) {
            g_full = 1;
            return;
        }
        b->p = q;
        b->cap = cap;
    }
    memcpy(b->p + b->n, p, n);
    b->n += n;
    g_bytes += n;
}

/* The replay's next n bytes of a section, or NULL at its end. */
const u8 *session_take(int s, u32 n)
{
    Buf *b = &session_play[s];
    if (!playing() || b->at + n > b->n) return NULL;
    b->at += n;
    return b->p + b->at - n;
}

static int deferred, confirming;
static u32 confirmed_vb;
void session_netplay_inputs(int enabled) { deferred = enabled && !g_session_replay; }
int session_inputs_deferred(void) { return deferred; }
u32 session_input_vblank(void) { return confirming ? confirmed_vb : port_vblank_count(); }

void session_confirmed_pads(u32 vb, u32 present, HostPad pads[HOST_PADS], s8 sticks[HOST_PADS][2])
{
    if (!deferred) return;
    confirming = 1;
    confirmed_vb = vb;
    session_pad(pads);
    for (int i = 0; i < HOST_PADS; i++) session_pad_other(i, &pads[i], sticks[i], (present >> i) & 1);
    confirming = 0;
}

void session_pad(HostPad *pad)
{
    /* Stamp the actual poll, including repeated reads in one blank. PORTREC1 replays by
     * read index, while --qa-pad-route samples the same blank directly. */
    u32 read = g_reads++, vb = session_input_vblank();
    if (playing() && read < session_play_reads) {
        PadEntry pe;
        while (session_play[PAD].at + sizeof pe <= session_play[PAD].n) {
            memcpy(&pe, session_play[PAD].p + session_play[PAD].at, sizeof pe);
            if (pe.read > read) break;
            session_take(PAD, sizeof pe);
            if (pe.vblank != vb && g_scrub_replaying) rewind_preview_fail("the replay fell out of step with the recorded input");
            if (pe.vblank != vb && !g_out_of_step++)
                port_log("session: replay out of step at pad read %u: recorded at vertical blank %u, now %u\n", read,
                         pe.vblank, vb);
            g_play_pad.buttons = pe.buttons;
            g_play_pad.l = pe.l;
            g_play_pad.r = pe.r;
            g_play_pad.x = pe.x;
            g_play_pad.y = pe.y;
        }
        *pad = g_play_pad;
    } else if (console_lockstep_pad(pad)) {
        /* the paired emulator frame's pad (lockstep.c) */
    } else if (g_session_replay && !g_ended++) {
        port_log("session: the recording ends at pad read %u (vertical blank %u); %s from here\n", read,
                 port_vblank_count(), input_live() ? "live input" : "no input (--live-input on reads the real pads)");
    }
    if (!g_session_replay) qa_trace_pad(pad, vb);
    if (read == 0 || memcmp(pad, &g_last, sizeof g_last)) {
        PadEntry e = {read, vb, pad->buttons, pad->l, pad->r, pad->x, pad->y};
        session_put(&session_rec[PAD], &e, sizeof e);
        g_last = *pad;
    }
}

s32 session_timer(s32 live)
{
    s32 v = console_lockstep_timer(live);
    if (playing() && session_play[TIMER].at < session_play[TIMER].n) {
        u32 z = 0, shift = 0;
        const u8 *c;
        while ((c = session_take(TIMER, 1)) != NULL) {
            z |= (u32)(*c & 0x7f) << shift;
            shift += 7;
            if (!(*c & 0x80)) break;
        }
        g_play_timer += (s32)((z >> 1) ^ (0u - (z & 1u)));
        g_timer_live = v, v = g_play_timer;
    } else if (g_until && g_ended) { /* resumed: the live timer goes on from the replay's by its own steps, never back */
        if (!g_timer_shifted) g_timer_shifted = 1, g_timer_shift = g_play_timer - g_timer_live;
        v += g_timer_shift;
    }
    if ((!np_silent() || session_inputs_deferred())) {
        u32 d = (u32)(v - g_timer_last), z = (d << 1) ^ (0u - (d >> 31));
        u8 bytes[5];
        u32 n = 0;
        do {
            bytes[n++] = (u8)((z & 0x7f) | (z > 0x7f ? 0x80 : 0));
            z >>= 7;
        } while (z);
        session_put(&session_rec[TIMER], bytes, n);
        g_timer_last = v;
    }
    return v;
}

void session_time(HostTime *t)
{
    console_lockstep_time(t);
    const u8 *p = session_take(RTC, sizeof *t);
    if (p) memcpy(t, p, sizeof *t);
    session_put(&session_rec[RTC], t, sizeof *t);
}

/* Blanks of the sound chip mixed ahead of the clock in real-clock play (gfx_audio.c tick_realtime): the game sees its
 * voices and a movie's sound move on, so a replay mixes as many at the same blank. Kept as a note with the blank it
 * came at: an older recording has none, and a note the replay has passed is dropped rather than read as a save. */
#define AHEAD_NAME "*audio-ahead"
static int ahead_mode(void); /* DP_SESSION_AHEAD (below) */

void session_mix_ahead(u32 blanks)
{
    u32 e[2] = {port_vblank_count(), blanks};
    if (blanks) session_save_read(AHEAD_NAME, e, sizeof e, 1);
}

static int ahead_next(u32 e[2])
{
    const Buf *b = &session_play[SAVES];
    if (!playing() || b->at + SAVE_NAME + 16u > b->n ||
        strncmp((const char *)b->p + b->at, AHEAD_NAME, SAVE_NAME))
        return 0;
    memcpy(e, b->p + b->at + SAVE_NAME + 8u, 8);
    return 1;
}

u32 session_mix_ahead_replayed(void)
{
    static int told;
    u32 e[2], n = 0;
    if (ahead_mode() == 2) return 0;
    while (ahead_next(e) && e[0] <= port_vblank_count()) {
        session_play[SAVES].at += SAVE_NAME + 16u;
        if (e[0] == port_vblank_count()) n += e[1];
        else if (!told++)
            port_log("session: replay passed the sound mixed ahead at vertical blank %u (now %u)\n", e[0],
                     port_vblank_count());
    }
    return n;
}

/* A save or note read at notes of sound mixed ahead: those the replay has passed are dropped (as session_mix_ahead_replayed
 * does), those for this blank or later stay; the result is where the first entry past them starts. DP_SESSION_AHEAD=old
 * (a game's default: PORT_SESSION_AHEAD 1): all dropped, as before 11-07, losing a later blank's sound; =drop: a planted fault. */
#define AHEAD_ENTRY (SAVE_NAME + 16u)

static int ahead_mode(void)
{
    static int mode = -1;
    char *v = NULL;
    size_t n;
    if (mode < 0) {
        mode = !_dupenv_s(&v, &n, "DP_SESSION_AHEAD") && v ? !strcmp(v, "old") ? 1 : !strcmp(v, "drop") ? 2 : 0 : PORT_SESSION_AHEAD;
        free(v);
    }
    return mode;
}

static u32 ahead_past(void)
{
    Buf *b = &session_play[SAVES];
    u32 e[2], q;
    while (ahead_next(e) && (ahead_mode() == 1 || e[0] < port_vblank_count())) b->at += AHEAD_ENTRY;
    for (q = b->at; ahead_next(e) && q + AHEAD_ENTRY <= b->n && !strncmp((const char *)b->p + q, AHEAD_NAME, SAVE_NAME);)
        q += AHEAD_ENTRY;
    return q;
}

/* The entry of len bytes at q is moved to the read position, the notes before it behind it. */
static int ahead_lift(u32 q, u32 len)
{
    Buf *b = &session_play[SAVES];
    u8 *t;
    if (q == b->at) return 1;
    t = malloc(len);
    if (!t) return 0;
    memcpy(t, b->p + q, len);
    memmove(b->p + b->at + len, b->p + b->at, q - b->at);
    memcpy(b->p + b->at, t, len);
    free(t);
    return 1;
}

/* host_save_read's result for name: -2 when the recording has none (read the file), else the recorded result. */
int session_save_replayed(const char *name, void *buf, u32 size)
{
    Buf *b = &session_play[SAVES];
    u32 q = ahead_past(), len;
    if (q > b->at && q + SAVE_NAME + 8u > b->n) return -2; /* only notes left: none is a save */
    if (q > b->at) { /* the save after the notes is the one read: it is taken from there */
        memcpy(&len, b->p + q + SAVE_NAME + 4, 4);
        len = SAVE_NAME + 8u + (len < b->n - q - SAVE_NAME - 8u ? len : b->n - q - SAVE_NAME - 8u);
        if (!ahead_lift(q, len)) return -2;
    }
    const u8 *h = session_take(SAVES, SAVE_NAME + 8u);
    s32 got;
    u32 n;
    if (!h) return -2;
    memcpy(&got, h + SAVE_NAME, 4);
    memcpy(&n, h + SAVE_NAME + 4, 4);
    const u8 *data = n ? session_take(SAVES, n) : NULL;
    if (strncmp((const char *)h, name, SAVE_NAME) || (n && (n != size || !data))) {
        port_log("session: replay reads save %s, the recording has %.32s: the file is read\n", name,
                 (const char *)h);
        return -2;
    }
    if (data) memcpy(buf, data, size);
    return got;
}

/* Something other than a save that a run keeps with them: an older recording without it stays in step. */
int session_note_replayed(const char *name, void *buf, u32 size)
{
    Buf *b = &session_play[SAVES];
    u32 n, q = ahead_past(); /* the note may follow notes of sound mixed ahead: those stay for their blank */
    if (!playing() || q + SAVE_NAME + 8u > b->n || strncmp((const char *)b->p + q, name, SAVE_NAME)) return 0;
    memcpy(&n, b->p + q + SAVE_NAME + 4, 4);
    if (n != size || q + SAVE_NAME + 8u + n > b->n) return 0;
    memcpy(buf, b->p + q + SAVE_NAME + 8u, size);
    if (!ahead_lift(q, SAVE_NAME + 8u + n)) return 0;
    b->at += SAVE_NAME + 8u + n;
    return 1;
}

void session_save_read(const char *name, const void *buf, u32 size, int got)
{
    u8 h[SAVE_NAME + 8u] = {0};
    s32 g = got;
    u32 n = got == 1 ? size : 0u;
    strncpy_s((char *)h, SAVE_NAME, name, _TRUNCATE);
    memcpy(h + SAVE_NAME, &g, 4);
    memcpy(h + SAVE_NAME + 4, &n, 4);
    session_put(&session_rec[SAVES], h, sizeof h);
    if (n) session_put(&session_rec[SAVES], buf, n);
}

u32 session_reads(void) { return g_reads; }
int session_replaying(void) { return g_session_replay; }

/* Words a recording keeps at its header's end, for what a game's play had on that its old recordings did not. */
char session_marks[MARKS], session_header[SESSION_HEADER];

void session_mark(const char *word)
{
    if (np_silent() && !session_inputs_deferred()) return;
    size_t used = strlen(session_marks);
    if (strlen(word) + sizeof " mark=" > MARKS - used) {
        port_log("session: no space for mark %s, recording incomplete\n", word);
        g_full = 1;
        return;
    }
    sprintf_s(session_marks + used, MARKS - used, " mark=%s", word);
}

/* session_preview.c: a preview swaps the replay's whole state for its own, and back. */
void session_play_swap(SessionPlayState *s)
{
    SessionPlayState was = {g_session_replay, g_ended, g_out_of_step, g_until, session_play_reads, g_play_timer, g_timer_live, g_play_pad};
    g_session_replay = s->replay, g_ended = s->ended, g_out_of_step = s->out_of_step, g_until = s->until;
    session_play_reads = s->reads, g_play_timer = s->timer, g_timer_live = s->timer_live, g_play_pad = s->pad;
    *s = was;
}

void session_play_seek(const SessionCursor *c) { g_reads = c->reads, g_play_timer = c->timer, g_play_pad = c->last, g_out_of_step = 0; }

void session_cursor(SessionCursor *c)
{
    for (int i = 0; i < ALL; i++) c->len[i] = session_rec[i].n;
    c->bytes = g_bytes, c->reads = g_reads, c->full = g_full || !session_recording();
    c->marks = (u32)strlen(session_marks), c->timer = g_timer_last, c->last = g_last;
    session_other_cursor(c, NULL);
    session_events_cursor(c, NULL);
    if (g_scrub_replaying) session_preview_cursor(c, g_play_timer, &g_play_pad);
}

void session_truncate(const SessionCursor *c)
{
    if (g_scrub_replaying) { /* the live recording is only read */
        session_preview_from(c);
        return;
    }
    for (int i = 0; i < ALL; i++) session_rec[i].n = c->len[i];
    g_bytes = c->bytes, g_reads = c->reads, g_full = c->full;
    session_marks[c->marks] = 0, g_timer_last = c->timer, g_last = c->last;
    session_other_cursor(NULL, c);
    session_events_cursor(NULL, c);
}

int session_write(const char *path, const char *header)
{
    SessionCursor c;
    session_cursor(&c);
    return session_write_prefix(path, header, &c, port_vblank_count());
}
