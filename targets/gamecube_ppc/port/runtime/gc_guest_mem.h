/* Release compilation of translated functions only. Include the reference
 * declarations and slow paths before routing hot loads and stores. */
#ifndef GC_GUEST_MEM_H
#define GC_GUEST_MEM_H
#include "gc_inline_mem.h"

#ifdef _MSC_VER
#pragma warning(disable : 4702) /* what follows a call that never returns, such as a game's halt loop */
#endif

#define rd8 gc_inline_rd8
#define rd16 gc_inline_rd16
#define rd32 gc_inline_rd32
#define rd64 gc_inline_rd64
#define rdf32 gc_inline_rdf32
#define rdf64 gc_inline_rdf64
#define wr8 gc_inline_wr8
#define wr16 gc_inline_wr16
#define wr32 gc_inline_wr32
#define wr64 gc_inline_wr64
#define wrf32 gc_inline_wrf32
#define wrf64 gc_inline_wrf64
#define wrf32d gc_inline_wrf32d
#endif
