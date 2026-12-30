#include <share.h>
#include "w32_history.h"
#include "w32.h"
#include "host.h"
#include "native_game.h"
#include "w32_windows.h"

extern volatile u32 w_watch;
u32 w_focused=1,w_x=320,w_y=240;
static u32 pending[1024][2],used,buttons;
u32 w_script;
int w_route_mark;
static int polling;
static u32 pressed_button;

static int child_button(u32 msg,u32 point)
{
    if (msg!=0x201 && msg!=0x202) return 0;
    u32 down=pressed_button;
    pressed_button=0;
    for (u32 i=32;i>0;--i) {
        Window *w=w_windows+i-1;
        if (!w->hwnd || w->parent!=w_window || !w->visible || w->atom!=0x80 ||
            (u32)(s16)point-w->rect[0]>=w->rect[2]-w->rect[0] ||
            (u32)(s16)(point>>16)-w->rect[1]>=w->rect[3]-w->rect[1]) continue;
        if (w->style&0x08000000) return 1;
        if (msg==0x201) pressed_button=w->hwnd;
        else if (down==w->hwnd) {
            u32 kind=w->style&15;
            if (kind==3) w->user=!w->user;
            if (kind==9) {
                u32 first=i-1;
                while (first && !(w_windows[first].style&0x20000)) --first;
                for (u32 j=first;j<32;++j) {
                    Window *v=w_windows+j;
                    if (!v->hwnd || v->parent!=w->parent) continue;
                    if (j>first && (v->style&0x20000)) break;
                    if (v->atom==0x80 && (v->style&15)==9) v->user=v==w;
                }
            }
            w_post(0x111,w->id&65535,w->hwnd);
        }
        return 1;
    }
    return msg==0x202 && down;
}

static void raw(int code,int down)
{
    /* F7 is local to the opt-in route verifier, never guest input. */
    if (code==64 && host_arg("--verify-route")) {
        if (down) w_route_mark=1;
        return;
    }
    if (used>=1024) w_fail("host key overflow",used);
    pending[used][0]=(u32)code; pending[used++][1]=(u32)down;
}

/* Scripted mouse and key events, headless or in a window that reads no
 * device (--live-input off), use guest milliseconds. Static menus can
 * wait for input indefinitely without presenting another frame. Lines are
 * "ms x y held" (absolute), "ms move dx dy", "ms held mask" (buttons only,
 * for a guest that recentres the cursor), "ms key usage down", "ms calls on"
 * (call trace for part of a run) or "ms shot", which saves the current
 * picture as shot-<ms>.bmp. A GPU title is mid-frame here: its next Present
 * is saved. "ms stop" ends the run normally, with its reports, after the
 * frame under way. With --pointer-live 1 lines added to the file while the game runs
 * are played too, and "+ms" counts from the later of now and the last line. */
enum { P_AT, P_MOVE, P_KEY, P_SHOT, P_HELD, P_CALLS, P_STOP };
typedef struct { u32 ms,x,y,held,kind; } PointerEvent;
static PointerEvent pointer[16384];
static FILE *script;
static u32 pointer_count,next_pointer;

/* Escape is the guest's own key: it skips, pauses and goes back. The base
 * would open its title bar menu with it, which F10 still does. */
static int guest_key(int code,int down)
{
    if (code!=41 || (down && (host_scene_paused() || input_kbm_menu_is_open() || host_text_active()))) return 0;
    raw(code,down);
    return 1;
}

static void script_lines(void)
{
    char line[128],extra;
    long at=ftell(script);
    while (fgets(line,sizeof line,script)) {
        PointerEvent e={0};
        int end=0,later=line[0]=='+';
        if (!strchr(line,'\n') && host_arg("--pointer-live")) { fseek(script,at,SEEK_SET); break; }
        const char *text=line+later;
        int ok=sscanf_s(text,"%u key %u %u %c",&e.ms,&e.x,&e.y,&extra,1u)==3 && e.x<232 && e.y<2;
        if (ok) e.kind=P_KEY;
        else if (sscanf_s(text,"%u move %d %d %c",&e.ms,(int *)&e.x,(int *)&e.y,&extra,1u)==3) {
            ok=1; e.kind=P_MOVE;
        } else if (sscanf_s(text,"%u held %u %c",&e.ms,&e.held,&extra,1u)==2 && e.held<8) {
            ok=1; e.kind=P_HELD;
        } else if (sscanf_s(text,"%u calls %u %c",&e.ms,&e.x,&extra,1u)==2 && e.x<2) {
            ok=1; e.kind=P_CALLS;
        } else if (sscanf_s(text,"%u shot%n",&e.ms,&end)==1 && end) {
            ok=1; e.kind=P_SHOT;
        } else if (sscanf_s(text,"%u stop%n",&e.ms,&end)==1 && end) {
            ok=1; e.kind=P_STOP;
        } else ok=sscanf_s(text,"%u %u %u %u %c",&e.ms,&e.x,&e.y,&e.held,&extra,1u)==4 &&
            e.x<65536 && e.y<65536 && e.held<8;
        u32 last=pointer_count ? pointer[pointer_count-1].ms : 0;
        if (later) e.ms+=last>w_ms ? last : w_ms;
        if (!ok || pointer_count>=ARRAYSIZE(pointer) || e.ms<last)
            w_fail("invalid pointer script line",pointer_count+1);
        pointer[pointer_count++]=e;
        at=ftell(script);
    }
    if (ferror(script) || !pointer_count) w_fail("unreadable pointer script",0);
    clearerr(script);
}

void w_input_init(void)
{
    const char *path=host_arg("--pointer-script");
    if (path) {
        script=_fsopen(path,"rb",_SH_DENYNO);
        if ((!w_headless && input_live()) || w_playback || input_scripted() || !script)
            w_fail("pointer script requires --headless or --live-input off",0);
        script_lines();
        if (!host_arg("--pointer-live")) { fclose(script); script=NULL; }
    }
    if (!w_headless && input_live()) {
        host_game_key=raw;
        host_console_key=guest_key;
        pg_native_mouse_mode(PG_MOUSE_LOOK);
    }
}

void w_focus(u32 on)
{
    if (on==w_focused) return;
    w_focused=on;
    w_pack_focus(on);
    if (!on) {
        for (u32 i=0;i<3;++i) if (buttons&(1u<<i)) w_post(0x202+3*i,0,w_client_point());
        w_clear_keys(); buttons=pressed_button=0;
        if (!w_replaying) w_pack_pause();
    }
    w_post(0x1c,on,0); w_post(6,on,0); w_post(on ? 7 : 8,0,0);
}

void w_apply(u32 kind,u32 code,u32 value)
{
    if (!kind && !code) { w_focus(value); return; }
    if (!w_focused) return;
    if (!kind) { if (code!=63) w_key(code,value); return; } /* F6 belongs to the host. */
    w_pack_event(1,code,value);
    u32 msg=0x200;
    if (!code) w_cursor(w_x+value,w_y);
    else if (code==4) w_cursor(w_x,w_y+value);
    else if (code==8) msg=0x20a;
    else {
        u32 bit=1u<<(code-12);
        buttons=value ? buttons|bit : buttons&~bit;
        msg=0x201+(code-12)*3+(value ? 0 : 1);
    }
    u32 wp=(buttons&3)|((buttons&4)<<2);
    u32 point=w_client_point();
    if (!child_button(msg,point)) w_post(msg,wp|(code==8 ? value<<16 : 0),point);
}

static void mouse(u32 held,u32 pressed)
{
    for (u32 i=0;i<3;++i) {
        u32 mask=1u<<i;
        if ((pressed&mask) && !(buttons&mask)) w_transition(1,12+i,128);
        if ((buttons^held)&mask) w_transition(1,12+i,held&mask ? 128 : 0);
    }
}

void w_poll_input(void)
{
    if (polling || !w_window) return;
    polling=1;
    if (w_replaying) w_replay_input();
    else if (w_playback) w_play_input();
    else if (!w_headless && input_live()) {
        /* Another guest thread may pass any given millisecond, so measure
         * the interval. A rewind makes the difference large and pumps. */
        static u32 pumped;
        int due=w_ms-pumped>=4;
        if (due) {
            pumped=w_ms;
            u64 begin=w_host_begin();
            gfx_pump();
            w_host_end(begin);
        }
        for (u32 i=0;i<used;++i) w_transition(0,pending[i][0],pending[i][1]);
        used=0;
        if (due) {
            HostPad pads[HOST_PADS];
            PgNativeMouse m;
            host_pads_read(pads);
            if (pg_native_mouse(&m)) {
                if (m.dx) w_transition(1,0,(u32)(s32)m.dx);
                if (m.dy) w_transition(1,4,(u32)(s32)m.dy);
                if (m.wheel) w_transition(1,8,(u32)m.wheel*120);
                mouse(m.buttons,m.pressed);
            }
        }
    } else if (pointer_count) {
        if (!w_headless && !(w_ms%4)) {
            u64 begin=w_host_begin();
            gfx_pump();
            w_host_end(begin);
        }
        static u32 looked;
        if (script && w_ms-looked>=50) { looked=w_ms; script_lines(); }
        while (next_pointer<pointer_count && pointer[next_pointer].ms<=w_ms) {
            PointerEvent e=pointer[next_pointer++];
            if (e.kind==P_SHOT) {
                char name[32];
                sprintf_s(name,sizeof name,"shot-%u.bmp",e.ms);
                if (!w_replaying) w_shot(name);
                continue;
            }
            if (e.kind==P_STOP) { w_stop=1; continue; }
            if (e.kind==P_CALLS) { w_trace=w_trace_calls=(int)e.x; w_watch|=e.x; continue; }
            if (e.kind==P_HELD) { mouse(e.held,0); continue; }
            if (e.kind==P_KEY) { w_transition(0,e.x,e.y); continue; }
            if (e.kind==P_MOVE) {
                if (e.x) w_transition(1,0,e.x);
                if (e.y) w_transition(1,4,e.y);
                continue;
            }
            if (e.x!=w_x) w_transition(1,0,e.x-w_x);
            if (e.y!=w_y) w_transition(1,4,e.y-w_y);
            mouse(e.held,0);
        }
    } else if (input_scripted()) {
        static const u32 masks[]={HOST_PAD_UP,HOST_PAD_DOWN,HOST_PAD_LEFT,HOST_PAD_RIGHT,HOST_PAD_START,HOST_PAD_B};
        static const u32 codes[]={82,81,80,79,40,41};
        u32 trigger[2],b=input_script_buttons(0,trigger);
        for (u32 i=0;i<6;++i)
            if ((w_script^b)&masks[i]) w_transition(0,codes[i],!!(b&masks[i]));
        mouse(!!(b&HOST_PAD_A),0);
        w_script=b;
    }
    polling=0;
}

void w_state_input(Snapshot *s)
{
    SAVE(next_pointer);
    SAVE(pressed_button); SAVE(buttons);
    SAVE(w_script);
    SAVE(w_focused);
    SAVE(w_x);
    SAVE(w_y);
    SAVE(polling);
}

void w_input_reset(void)
{
    used=0;
    next_pointer=0;
    while (next_pointer<pointer_count && pointer[next_pointer].ms<=w_ms) ++next_pointer;
}
