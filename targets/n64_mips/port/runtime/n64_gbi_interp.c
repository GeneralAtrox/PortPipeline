#include "n64_gbi.h"
#include "present.h"
#include "console.h"
#include "frame_capture.h"

int interpolate=1,between;
u32 draws;
typedef struct { float p[4]; } Position;
static Position previous[MAX_VERTS];
static u32 sources[MAX_VERTS];
static u32 last_vi,prev_count;
static int pending;

void gbi_reset(void) { pending=0; prev_count=0; last_vi=0; }

static void show(void) {
    fcap_poll_frame(m.vi+1);
    rdp_draw(&frame);
    if (!port_speed_skip_present()) present_show();
    draws++;
}
void gbi_finish(void) {
    if (pending) { show(); pending=0; }
}
/* Culling and tile counts change the draw order. Match by the guest
 * vertex, then weld duplicate positions (including UV and lighting seams).
 * Reused meshes with ambiguous motion keep their endpoint. Neither table
 * can be more than half full. Entries are one-based indices. */
enum { MASK=2*MAX_VERTS-1 };
typedef struct { u32 index,match; } MotionEntry;
static MotionEntry by_source[MASK+1],by_position[MASK+1];

static u32 hash_position(const float p[4]) {
    u32 bits[4],h=0;
    memcpy(bits,p,sizeof(bits));
    for (int j=0;j<4;j++) h=(h^(p[j]==0?0:bits[j]))*16777619u;
    return (h^(h>>16))&MASK;
}
static int same(const float a[4],const float b[4]) {
    return a[0]==b[0] && a[1]==b[1] && a[2]==b[2] && a[3]==b[3];
}
static MotionEntry *lookup(u32 source) {
    u32 h=(source*2654435761u);
    h=(h^(h>>16))&MASK;
    while (by_source[h].index && sources[by_source[h].index-1]!=source) h=(h+1)&MASK;
    return by_source+h;
}
static void midpoint(void) {
    static u32 group[MAX_VERTS];
    memset(by_source,0,sizeof(by_source));
    memset(by_position,0,sizeof(by_position));
    for (u32 i=0;i<prev_count;i++) if (sources[i]) {
        MotionEntry *e=lookup(sources[i]);
        if (!e->index) e->index=e->match=i+1;
        else if (!same(previous[e->index-1].p,previous[i].p)) e->match=0;
    }
    for (u32 i=0;i<frame.count;i++) if (frame.source[i]) {
        const float *p=frame.v[i].p;
        u32 h=hash_position(p);
        while (by_position[h].index && !same(frame.v[by_position[h].index-1].p,p))
            h=(h+1)&MASK;
        group[i]=h;
        MotionEntry *e=by_position+h;
        if (!e->index) e->index=i+1;
        u32 match=lookup(frame.source[i])->match;
        if (!match || e->match==UINT32_MAX) continue;
        const float *q=previous[match-1].p;
        if (p[3]<=0 || q[3]<=0 || fabsf(p[3]-q[3])>p[3]*0.2f ||
            fabsf(p[0]-q[0])+fabsf(p[1]-q[1])>=p[3]*0.2f) continue;
        if (e->match && !same(previous[e->match-1].p,q)) e->match=UINT32_MAX;
        else e->match=match;
    }
    for (u32 i=0;i<frame.count;i++) if (frame.source[i]) {
        u32 match=by_position[group[i]].match;
        if (!match || match==UINT32_MAX) continue;
        for (int j=0;j<4;j++)
            frame.v[i].p[j]=(frame.v[i].p[j]+previous[match-1].p[j])*0.5f;
    }
}
void gbi_present(void) {
    if (interpolate && (extra_fps()==0 || extra_fps()>=60) && prev_count && m.vi-last_vi==2) {
        /* Draw the midpoint now. The next VI draws the unmodified endpoint,
         * keeping the two presentations a tick apart without guest changes. */
        static Position current[MAX_VERTS];
        for (u32 i=0;i<frame.count;i++) memcpy(current[i].p,frame.v[i].p,sizeof(Position));
        midpoint();
        between=1;
        show();
        between=0;
        for (u32 i=0;i<frame.count;i++) memcpy(frame.v[i].p,current[i].p,sizeof(Position));
        pending=1;
    } else show();
    last_vi=m.vi;
    prev_count=frame.count;
    memcpy(sources,frame.source,frame.count*sizeof(u32));
    for (u32 i=0;i<frame.count;i++) memcpy(previous[i].p,frame.v[i].p,sizeof(Position));
}
