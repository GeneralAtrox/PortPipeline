/* Standalone interpolation checks without a presenter or a device. */
#include "../runtime/n64_gbi_interp.c"
#include "../runtime/n64_gbi_wide.c"
#include <assert.h>

Frame frame;
Machine m;
GfxState g_gfx;
static u32 presentations;
static float x;
void rdp_draw(Frame *f) {
    presentations++;
    x=f->v[3].p[0];
}
int port_speed_skip_present(void) { return 1; }
void present_show(void) {}
unsigned extra_fps(void) { return 60; }
void fcap_poll_frame(u32 vi) { (void)vi; }
static void widescreen(void) {
    Scissor s=gbi_scissor(8,8,312,232);
    s=scissor_pixels(&s,640,480);
    assert(s.left==16 && s.top==16 && s.right==624 && s.bottom==464);
    g_gfx.draw_w=2560;
    g_gfx.draw_h=1600;
    gbi_wide();
    s=gbi_scissor(8,8,312,232);
    assert(s.left==0 && s.top==0 && s.right==1 && s.bottom==1);
    s=gbi_scissor(95,40,225,120);
    s=scissor_pixels(&s,2560,1600);
    assert(s.left==846 && s.right==1714 && s.top==266 && s.bottom==800);

    /* Rolled repeat-textured backdrop followed by a discrete HUD quad. */
    frame.count=12;
    Vertex *q=frame.v;
    for (int i=0;i<6;i++) {
        int right=i==2 || i>=4,top=i==0 || i==3 || i==5;
        q[i].p[0]=(right?8.0f:-8.0f)+(top?0.25f:0);
        q[i].p[1]=top?12.0f:-12.0f;
        q[i].p[2]=q[i].p[3]=10;
        q[i].base=1;
        q[i].uv[0]=right?64.0f:0;
        q[i+6].p[3]=1;
    }
    Vertex hud[6];
    memcpy(hud,q+6,sizeof(hud));
    gbi_backdrop();
    assert(q[0].p[0]==-23.75f && q[2].p[0]==24);
    assert(q[0].uv[0]==-64 && q[2].uv[0]==128);
    assert(!memcmp(q,q+3,sizeof(*q)) && !memcmp(q+2,q+4,sizeof(*q)));
    assert(!memcmp(hud,q+6,sizeof(hud)));
    memset(&frame,0,sizeof(frame));
    wide=1;
}
int main(void) {
    widescreen();
    /* A newly inserted sprite shifts both triangles. Their common corner
     * has two different sources, only one of which survived culling. */
    prev_count=3;
    sources[0]=1;
    sources[1]=2;
    sources[2]=3;
    previous[0]=(Position){{0.125f,0,0,1}};
    previous[1]=(Position){{0,0.125f,0,1}};
    previous[2]=(Position){{0,0,0,1}};
    frame.count=9;
    for (u32 i=0;i<frame.count;i++) frame.v[i].p[3]=1;
    frame.source[3]=1;
    frame.source[4]=2;
    frame.source[5]=3;
    frame.source[6]=4;
    frame.source[7]=2;
    frame.source[8]=5;
    frame.v[4].p[1]=frame.v[7].p[1]=0.25f;
    frame.v[5].p[0]=-0.125f;
    frame.v[8].p[0]=0.75f;
    frame.v[6].uv[0]=32;
    midpoint();
    for (u32 i=0;i<3;i++) assert(frame.v[i].p[0]==0 && frame.v[i].p[1]==0);
    assert(frame.v[3].p[0]==0.0625f && frame.v[6].p[0]==0.0625f);
    assert(frame.v[4].p[1]==0.1875f && frame.v[7].p[1]==0.1875f);
    assert(frame.v[5].p[0]==-0.0625f && frame.v[8].p[0]==0.75f);
    /* Two previous instances of one mesh cannot identify its motion. */
    sources[2]=1;
    midpoint();
    assert(frame.v[3].p[0]==0.0625f && frame.v[6].p[0]==0.0625f);
    /* Presentation must put the guest endpoint back immediately. The next
     * VI displays it once. A reset must discard any queued endpoint. */
    gbi_reset();
    m.vi=10;
    gbi_present();
    assert(presentations==1 && !pending);
    frame.v[3].p[0]=frame.v[6].p[0]=0.125f;
    m.vi+=2;
    gbi_present();
    assert(presentations==2 && pending && x==0.09375f);
    assert(frame.v[3].p[0]==0.125f);
    gbi_finish();
    gbi_finish();
    assert(presentations==3 && !pending && x==0.125f);
    m.vi+=2;
    gbi_present();
    gbi_reset();
    gbi_finish();
    assert(presentations==4 && !pending);
    interpolate=0;
    gbi_present();
    m.vi+=2;
    gbi_present();
    assert(presentations==6 && !pending);
    return 0;
}
