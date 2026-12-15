#pragma once
/* Display-list state shared by the GBI decoder and its rectangle and
 * background drawing (n64_gbi_rect.c). */
#include "n64_gbi.h"
typedef struct { float mat[4][4]; } Matrix;
typedef struct {
    Matrix model[32],proj;
    u32 top,seg[16],geom,lights,other[2],cc[2],env,prim,fill,depth,image,tile;
    float scale[2],viewport[4],pixel,py;
    Scissor clip,raw; /* raw: the scissor in color-image pixels */
    int offscreen,screen;
    u32 fog,factors,half,blend_color;
    u8 light[9][16];
    Vertex v[64];
    u32 source[64];
    Tmem t;
    int textured,blend,s2dex;
} Gbi;
extern Gbi gbi_s;
#define g gbi_s
#define physical gbi_physical
#define emit gbi_emit
extern u32 image_last;
u32 physical(u32 p);
void emit(Vertex v,int rect,u32 tile,u32 source);
void image_scale(u32 last);
void rectangle(u32 a,u32 b,u32 st,u32 delta);
void bg_draw(u32 obj,int scaled);
