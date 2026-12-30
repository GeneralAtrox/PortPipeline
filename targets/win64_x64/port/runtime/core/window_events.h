/* What a window hears while it is made and first shown. */
#pragma once
#include "w64.h"
typedef struct WindowArgs { u64 cls,title,parent,menu,instance,param; } WindowArgs;
/* 0 when the window procedure refused the window. */
int w_window_made(Machine *,u64 hwnd,const WindowArgs *);
void w_window_shown(Machine *,u64 hwnd);
