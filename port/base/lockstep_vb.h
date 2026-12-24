/* lockstep_vb.c: the port's half of the lockstep check for a console whose game counts its own frames (the Saturn). */
#ifndef LOCKSTEP_VB_H
#define LOCKSTEP_VB_H

#include "lockstep_spec.h"

extern int lsv_hook;                        /* 1: call lsv_enter / lsv_leave around each guest function */
void lsv_init(const LsMem *mem);            /* the console's guest memory, before the options */
int lsv_option(const char *arg, const char *value); /* the --lockstep options: the arguments taken, 0 if not one */
void lsv_vblank(void);                      /* each vertical blank, before the game's handler */
int lsv_pad(HostPad *pad);                  /* each pad read: 1 if the emulator's frame gave it */
int lsv_time(HostTime *t);                  /* each clock read: 1 if the emulator's frame gave it */
void lsv_enter(int cpu, u32 fn);            /* a guest function at fn starts on CPU cpu (0 the main one) */
void lsv_leave(int cpu, u32 fn);            /* and returns */
void lsv_close(void);                       /* the trace and the coverage, at exit */

#endif
