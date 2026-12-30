/* ASan's marks on a fiber's stack, cleared where the kit leaves frames without returning from them.
 * An instrumented function marks the bytes round its locals as it starts and clears them as it returns. A longjmp skips
 * the clearing; on a thread's own stack ASan does it instead (__asan_handle_no_return), but on a fiber it logs "ignoring
 * requested __asan_handle_no_return" and leaves the marks, and a later frame there is reported as a stack-buffer-overflow
 * (a Saturn game's window at vertical blank 2,012 and a Dreamcast game's object loop, 2026-12-26). A deleted fiber's marks
 * stay too, and the next fiber can get the same addresses. So:
 *   stack_clean(0)  first thing where a longjmp lands: the committed stack below the caller
 *   stack_clean(1)  first thing in a fiber's entry: the whole reserve below the caller
 * Nothing live is below the caller at either place. Without /fsanitize=address it is nothing at all.
 * Nearest existing: port/runtime/coro.c - it turns its own stack copies off under ASan; fibers and longjmp stay on. */
#ifndef STACK_CLEAN_H
#define STACK_CLEAN_H
#include "asan_enabled.h"
#if PG_ASAN_ENABLED
#include <stddef.h>
/* Declared here: <sanitizer/asan_interface.h> is not on the Build Tools' default include path. */
extern void __asan_unpoison_memory_region(const volatile void *addr, size_t size);
#include <windows.h>
#include <intrin.h>
/* from the TEB, which SwitchToFiber keeps to the running fiber: StackLimit and DeallocationStack, the reserve's bottom */
#ifdef _WIN64
#define STACK_CLEAN_LOW(whole) __readgsqword((whole) ? 0x1478 : 0x10)
#else
#define STACK_CLEAN_LOW(whole) __readfsdword((whole) ? 0xe0c : 0x8)
#endif
#if defined(__clang__)
#define PG_NO_ASAN __attribute__((no_sanitize("address")))
#else
#define PG_NO_ASAN __declspec(no_sanitize_address)
#endif
__declspec(noinline) PG_NO_ASAN static void stack_clean(int whole)
{
    const char *low = (const char *)STACK_CLEAN_LOW(whole), *top = (const char *)_AddressOfReturnAddress();
    if (low < top) __asan_unpoison_memory_region(low, (size_t)(top - low));
}
#else
#define stack_clean(whole) ((void)0)
#endif
#endif
