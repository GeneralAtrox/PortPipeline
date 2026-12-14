#include "n64_gbi.h"
#include "present.h"

float wide=1,tall=1;
void gbi_wide(void) {
    float aspect=(float)g_gfx.draw_w/(float)g_gfx.draw_h;
    wide=fmaxf(1,aspect*0.75f);
    tall=fmaxf(1,(4.0f/3.0f)/aspect);
}

/* Keep subviewports in guest pixels. Only an entire overscan-inset
 * screen may use the margins opened by a wider camera. */
Scissor gbi_scissor(float x,float y,float r,float d) {
    if (wide>1 && x<=8 && y<=8 && r>=312 && d>=232)
        return (Scissor){0,0,1,1};
    return (Scissor){0.5f+(x-160)/(320*wide),0.5f+(y-120)/(240*tall),
                     0.5f+(r-160)/(320*wide),0.5f+(d-120)/(240*tall)};
}

/* A scaled guest edge can pass through a host pixel. Keep that pixel so
 * fractional dialog bounds don't shave the first column off a glyph.
 * Absorb roundoff at exact integer boundaries before rounding outward. */
Scissor scissor_pixels(const Scissor *s,float w,float h) {
    return (Scissor){floorf(s->left*w+0.0005f),floorf(s->top*h+0.0005f),
                     ceilf(s->right*w-0.0005f),ceilf(s->bottom*h-0.0005f)};
}

/* A perspective sky strip can roll with the camera. Continue its outer
 * edges along the original two axes, including S/T, so the repeat sampler
 * sees the same texel density and phase through the old screen edge. */
static int sky_panel(const Vertex *q) {
    if (q->p[3]<=1 || q->p[2]<0.99f*q->p[3] || !q->base ||
        (q->mode&31) || (q->wrap&2)) return 0;
    for (int i=1;i<6;i++)
        if (q[i].p[3]!=q->p[3] || q[i].base!=q->base) return 0;
    return !memcmp(q[0].p,q[3].p,sizeof(q->p)) &&
           !memcmp(q[2].p,q[4].p,sizeof(q->p)) &&
           q[5].p[0]-q[0].p[0]>q->p[3]/wide &&
           q[0].p[1]-q[1].p[1]>q->p[3];
}
static void extend(Vertex *v,const Vertex *opposite,float n) {
    for (int i=0;i<2;i++) {
        v->p[i]+=n*(v->p[i]-opposite->p[i]);
        v->uv[i]+=n*(v->uv[i]-opposite->uv[i]);
    }
}
void gbi_backdrop(void) {
    if (wide<=1) return;
    u32 i=0;
    while (i+6<=frame.count && frame.v[i].mode==64) i+=6;
    if (i+6>frame.count || !sky_panel(frame.v+i)) return;
    Vertex *l=frame.v+i,*r=l;
    while (i+12<=frame.count && sky_panel(r+6) &&
           !memcmp(r[5].p,r[6].p,sizeof(r->p)) && !memcmp(r[2].p,r[7].p,sizeof(r->p))) {
        i+=6;
        r+=6;
    }
    float n=ceilf(wide-1);
    Vertex top=r[0],bottom=r[1];
    if (fmaxf(l[0].p[0],l[1].p[0])>-l->p[3]) {
        extend(l,l+5,n);
        extend(l+1,l+2,n);
        l[3]=l[0];
    }
    if (fminf(r[2].p[0],r[5].p[0])<r->p[3]) {
        extend(r+5,&top,n);
        extend(r+2,&bottom,n);
        r[4]=r[2];
    }
}

/* COPY rectangles have inclusive endpoints and advance four pixels per
 * S step. Keep HUD runs rigid, with a small gutter between adjacent glyphs.
 * Anchor the outer glyph, so adding a digit never pushes a counter offscreen. */
static int glyph(const Vertex *v) {
    return (v->mode&12)==8 && v->w==16 && v->h==16 && v->p[3]==1 &&
           fabsf(v->p[1])*tall>0.72f && fabsf(v->p[0])*wide>0.4f;
}
void gbi_hud(void) {
    if (wide<=1) return;
    float unit=1/(160*wide);
    for (u32 i=0;i+6<=frame.count;) {
        Vertex *v=frame.v+i;
        if (!glyph(v)) { i+=3; continue; }
        u32 n=1;
        while (i+6*(n+1)<=frame.count) {
            Vertex *next=v+6*n;
            float dx=next->p[0]-next[-6].p[0];
            if (!glyph(next) || next->p[1]!=v->p[1] || dx<11*unit || dx>17*unit) break;
            n++;
        }
        if (n>1 && n<=5) {
            int right=v->p[0]>0;
            float anchor=right?v[6*(n-1)].p[0]+1-1/wide:v->p[0]-1+1/wide;
            for (u32 j=0;j<n;j++) {
                float x=anchor+((float)j-(right?(float)n-1:0))*18*unit;
                float delta=x-v[j*6].p[0];
                for (u32 k=0;k<6;k++) v[j*6+k].p[0]+=delta;
            }
        }
        i+=6*n;
    }
}

/* The racing sky and ground are untextured orthographic gradients. Extend
 * just those edge-to-edge quads. Keep cloud sprites at their original size. */
void gbi_gradient(void) {
    if (wide<=1) return;
    for (u32 i=0;i+6<=frame.count && i<96;i+=3) {
        Vertex *q=frame.v+i;
        int sides=0;
        for (int j=0;j<6;j++) {
            Vertex *v=q+j;
            float x=v->p[0]*wide;
            if (v->p[3]!=1 || v->base || (v->mode&67) || fabsf(fabsf(x)-1)>0.01f) {
                sides=0;
                break;
            }
            sides|=x<0?1:2;
        }
        if (sides==3) {
            for (int j=0;j<6;j++) q[j].p[0]=copysignf(1,q[j].p[0]);
            i+=3;
        }
    }
}

/* A tiled orthographic sky may end just beyond the original viewport.
 * Continue its two outer columns by reflection, behind the 3D scene. */
void gbi_sky(void) {
    if (wide<=1 || frame.count<54 || frame.count+36>MAX_VERTS) return;
    for (int i=0;i<54;i++) {
        Vertex *v=&frame.v[i];
        if (v->p[3]!=1 || v->w!=32 || v->h!=32 || (v->mode&3)) return;
    }
    Vertex extra[36];
    u32 n=0;
    for (u32 row=0;row<3;row++) for (u32 side=0;side<2;side++) {
        Vertex *q=&frame.v[row*18+side*12];
        float edge=q[side?2:0].p[0];
        if (side?edge>=1:edge<=-1) continue;
        if (fabsf(edge)*wide<0.97f) return;
        for (int j=0;j<6;j++) {
            extra[n]=q[j];
            extra[n++].p[0]=2*edge-q[j].p[0];
        }
    }
    memmove(frame.source+n,frame.source,frame.count*sizeof(u32));
    memmove(frame.clip+n/3,frame.clip,frame.count/3*sizeof(Scissor));
    for (u32 i=0;i<n/3;i++) frame.clip[i]=frame.clip[n/3];
    memset(frame.source,0,n*sizeof(u32));
    memmove(frame.v+n,frame.v,frame.count*sizeof(Vertex));
    memcpy(frame.v,extra,n*sizeof(Vertex));
    frame.count+=n;
}
