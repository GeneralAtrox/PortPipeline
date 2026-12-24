/* Included by the generated stubs and dispatch table. */
#ifndef PORT_STUB_H
#define PORT_STUB_H

#include "rd_rt.h"

/* A call of the function at addr, which the port has no code for: logs it and ends the run (exit code 3), unless game.json
 * allow_stubs names it or the run is for bring-up (--allow-stubs, --survey 1). Then every call is counted and it
 * returns the stub's r0: 0, or with --survey 1 what runtime/survey.c forces. */
u32 port_stub(u32 addr, const char *name);

/* A call of library code for hardware no port has (modem, PPP, keyboard, light gun, microphone, serial port, crash
 * dump; tools/dead_hw.py): logged at the first call of each pc, never the end of the run. Returns 0, "no device"; the
 * generated stub returns another value where the library's callers take one for a failure. */
u32 port_dead_hw(u32 pc, const char *subsystem);

#endif
