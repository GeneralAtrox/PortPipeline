#pragma once
#include "n64.h"
#include <math.h>

enum { MAX_VERTS=65536, MAX_TEXELS=1048576, VI_GAMMA=8 };
/* Mode bits beyond the combiner state. RECT_FILTER marks texture rectangles
 * whose S/T are already RDP pixel-corner values; AVERAGE is G_TF_AVERAGE.
 * DEPTH_CLAMP draws without near/far depth clipping, depth clamped.
 * RECT_LIMIT keeps a rectangle's S/T within Vertex.lim. */
enum { DEPTH_MASK=512, RECT_FILTER=1024, AVERAGE=2048, DEPTH_CLAMP=4096, RECT_LIMIT=8192 };
typedef struct { float left,top,right,bottom; } Scissor;
typedef struct {
    float p[4],uv[2];
    u32 color,prim,env,cc0,cc1,mode;
    u32 base,w,h,wrap;
    u32 fog;
    float visibility;
    float lim[4]; /* lowest S, T, highest S, T */
} Vertex;
typedef struct {
    u32 fmt,size,line,start,palette,wrap[2],mask[2],shift[2],lo[2],hi[2];
} Tile;
typedef struct {
    u8 bytes[4096],swapped[512];
    u16 palette[256];
    Tile tile[8];
    u32 image,width,size,tlut,changed;
} Tmem;
typedef struct {
    u32 count,used,image; /* image: the guest color buffer composed, 0 if unknown */
    Vertex v[MAX_VERTS];
    Scissor clip[MAX_VERTS/3+1];
    u32 source[MAX_VERTS]; /* perspective vertex address + 1, zero for screen space */
    u32 tex[MAX_TEXELS];
} Frame;
extern Frame frame;
extern int f3dex,msaa,render,quiet_step,no_near;
extern float wide,tall;
void texture_cmd(Tmem *t,u32 a,u32 b,u32 addr);
void texture_bind(Tmem *t,u32 id,Vertex *v);
u32 rgba16(u32 w);
int ucode_s2dex(u32 addr,u32 size);
extern int task_s2dex;
void rdp_draw(Frame *f);
void n64_wide_check(const Frame *f); /* n64_wide_check.c */
void rdp_release(void);
void gbi_present(void);
void gbi_end_vi(void);
void gbi_wide(void);
Scissor gbi_scissor(float x,float y,float r,float d);
Scissor scissor_pixels(const Scissor *s,float w,float h);
void gbi_backdrop(void);
void gbi_sky(void);
void gbi_hud(void);
void gbi_gradient(void);
void monitor_write(u32 image);
/* Rasterize frame.v[first..] into a color image in RDRAM, up to `rows`. */
void target_write(u32 first,u32 addr,u32 width,u32 size,u32 rows);
int target_set(u32 addr,u32 width,u32 size);
void target_flush(void);
void capture_task(const char *path,u32 data,u32 size);
int replay_task(const char *path);
/* n64_fcap.c: the frame's records for the base's frame capture, called while g_fcap_on */
void fcap_begin(const Frame *f,int kept);
struct tagRECT; /* a Windows RECT */
void fcap_draw(const Frame *f,u32 i,u32 end,u32 mode,const struct tagRECT *clip);
void fcap_present(void);
extern u32 task_at,task_size; /* the last graphics task's display list */
void telemetry_begin(void); /* console_n64.c */
