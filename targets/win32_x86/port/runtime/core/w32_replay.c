#include "w32_history.h"

int w_playback;

int w_replaying;
typedef struct { u32 ms,kind,code,value; } Event;
static Event *events;
static u32 count,capacity,position;

void w_transition(u32 kind,u32 code,u32 value)
{
    if (!host_fixed_clock()) {
        session_clock(W_EVENT_MS,w_ms,0);
        session_clock(W_EVENT_CODE,(code<<1)|kind,0);
        session_clock(W_EVENT_VALUE,value,0);
    }
    if (count==capacity) {
        capacity+=1024;
        events=realloc(events,sizeof *events*capacity);
        if (!events) w_fail("input recording",capacity);
    }
    Event e={w_ms,kind,code,value};
    events[count++]=e;
    w_apply(kind,code,value);
}

void w_play_input(void)
{
    u32 at;
    while (session_clock_peek(W_EVENT_MS,0,0,&at) && at<=w_ms) {
        if (!session_clock_replay(W_EVENT_CODE) || !session_clock_replay(W_EVENT_VALUE))
            w_fail("session input truncated",at);
        session_clock(W_EVENT_MS,0,0);
        u32 key=session_clock(W_EVENT_CODE,0,0),code=key>>1;
        if ((key&1) && code!=0 && code!=4 && code!=8 && (code<12 || code>14))
            w_fail("session mouse offset",code);
        w_apply(key&1,code,session_clock(W_EVENT_VALUE,0,0));
    }
}

void w_session_frame(void)
{
    if (host_fixed_clock() && !w_playback) return;
    u32 at=(u32)w_clock_position();
    if (w_playback && (!session_clock_replay(W_FRAME_AT) || !session_clock_replay(W_FRAME_MS) ||
                       !session_clock_replay(W_FRAME_HASH))) w_fail("session frame missing",w_frames);
    u32 video=w_session_picture();
    if (session_clock(W_FRAME_AT,at,0)!=at || session_clock(W_FRAME_MS,w_ms,0)!=w_ms ||
        session_clock(W_FRAME_HASH,w_pcm_hash,0)!=w_pcm_hash ||
        (w_playback && !session_clock_replay(W_FRAME_HASH)) ||
        session_clock(W_FRAME_HASH,video,0)!=video) w_fail("session frame mismatch",w_frames);
}

void w_replay_input(void)
{
    while (position<count && events[position].ms<=w_ms) {
        Event e=events[position++];
        w_apply(e.kind,e.code,e.value);
    }
}

void w_input_cursor(Snapshot *s)
{
    u32 cursor=count;
    SAVE(cursor);
    if (s->load) position=cursor;
}

void w_replay_reset(int commit)
{
    if (commit) count=position;
    position=0;
}
