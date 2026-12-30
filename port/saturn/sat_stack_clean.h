/* The Saturn kit's name for base/stack_clean.h: ASan's marks on a fiber's stack, cleared where a longjmp lands (0) and
 * where a fiber starts (1). Nearest existing: port/base/stack_clean.h - the same code, shared with the Dreamcast. */
#ifndef SAT_STACK_CLEAN_H
#define SAT_STACK_CLEAN_H
#include "stack_clean.h"
#define sat_stack_clean(whole) stack_clean(whole)
#endif
