#pragma once
#include <windows.h>
#include <GL/gl.h>
#include "w32_packs.h"
#include "w32_history.h"

typedef struct { u32 address,stride,size; } GLArray;
typedef struct {
    u32 handle,owner,dc,strings[5],interval,last;
    HGLRC rc;
    GLArray arrays[37];
    u32 count,read,draw;
    int primitive,client;
} GLContext;

typedef struct {
    u32 id,w,h;
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ old;
    u32 *pixels;
    HANDLE pbuffer;
    HGLRC reader;
    int (WINAPI *drop_dc)(HANDLE,HDC);
    BOOL (WINAPI *drop)(HANDLE);
} Surface;
void gl_unbind(void);
int gl_drawable(Surface *s);
int gl_present(Surface *s);
void gl_release(Surface *s);
GLContext *gl_current(void);
PROC gl_extension(const char *name);
u32 gl_extensions(GLContext *g,WApi api,const u32 *a);
void *gl_pixels(u32 addr,u32 w,u32 h,u32 format,u32 type,int write,u32 depth);
const void *gl_indices(GLContext *g,u32 count,u32 type,u32 addr);
const char *gl_capabilities(void);
static inline float real32(u32 bits)
{
    float f;
    memcpy(&f,&bits,4);
    return f;
}
static inline double real64(const u32 *a)
{
    double d;
    memcpy(&d,a,8);
    return d;
}
