/* Host faults inside translated code. Kept out of w64.h, which every
   generated unit includes. */
#ifndef W64_FAULT_H
#define W64_FAULT_H
#include "space.h"

/* Follow the host's own crash report with the guest's evidence. */
void w_watch_faults(Machine *);
/* NULL unless --w64-imports asks for the log. */
extern FILE *w_import_log;
void w_log_import(Machine *,const char *name);
void w_log_result(Machine *,const char *name);
/* A COM method: the object's kind, the table slot, its arguments and result. */
void w_log_method(Machine *,u32 kind,u32 slot,const u64 args[5],u64 result);
void w_waits(Machine *); /* Where every guest thread stands. */
#endif
