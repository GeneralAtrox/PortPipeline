/* Sharing one host thread between the guest's main thread and its workers. */
#pragma once
#include "w64.h"
/* A worker has shown a frame. It waits, as at a real display, while the main
   thread gets its share of that frame or blocks. */
void w_shown(Machine *);
void w_next_frame(Machine *);
/* Work the guest left to other processors gets its share of the frame. */
void w_catch_up(Machine *);
/* A turn for the workers while the main thread keeps running. When it has gone
   many frames' worth of work without showing one and every worker is idle, they
   wait for time to pass, so it does. */
void w_share(Machine *);
/* Releases a lock. A thread that found it taken gets its turn before the owner
   can take it again, or a loop that polls under the lock would starve it. */
void w_leave(Machine *,u64 a,int cs,int shared);
/* Runs guest code like w_advance. *spun is set when it came straight back to
   where it began: a wait on memory that only another thread can end. */
u32 w_run(Machine *,u32 budget,int *spun);
