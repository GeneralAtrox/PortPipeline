/* Standalone widescreen checks without a presenter or a device. */
#include "../runtime/n64_gbi_wide.c"
#include <assert.h>

Frame frame;
Machine m;
GfxState g_gfx;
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
    return 0;
}
