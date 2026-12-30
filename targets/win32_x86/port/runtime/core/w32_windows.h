#pragma once
#include "w32.h"
void w_state_cursor(struct Snapshot *s);
void w_drop_cursor(void);
u32 w_visible_pointer(void);
u32 w_load_pointer(u32 name,int from_file);
u32 *w_pointer_frame(u32 *pixels,u32 width,u32 height);
typedef struct {
    u32 atom,instance,proc,generation,info[10];
    char name[128];
} Class;
typedef struct {
    u32 hwnd,atom,proc,generation,style,exstyle,user,instance,parent,id,rect[4],dirty,visible,dc,wide,menu,system,help,scroll[3][5];
    char title[260];
} Window;

extern Window w_windows[32];
Window *w_lookup_window(u32 hwnd);
Class *w_find_class(u32 name);
void w_window_gone(u32 hwnd);
int w_mode(u32 index,u32 *w,u32 *h);
u32 w_format_wide(u32 out,u32 fmt,u32 arg);
u32 w_try_format(u32 dest,const char *fmt,u32 arg);
u32 w_format_ansi(u32 dest,const char *fmt,u32 arg);
u32 w_character(u32 key,u32 shift,u32 ctrl);
