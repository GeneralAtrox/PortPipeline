/* Included after sat_game.h. An old generated tree has no native package
 * and keeps the complete feature path. Diagnostics remain in both modes. */
#ifndef SAT_NATIVE_H
#define SAT_NATIVE_H
#if defined(SAT_HOOK_COUNT) && SAT_HOOK_COUNT == 0
#define SAT_CALL_HOOKS 0
#ifdef PORT_LUA_MODS
#error A zero-hook Saturn build cannot intercept Lua call sites
#endif
#else
#define SAT_CALL_HOOKS 1
#endif

#ifdef SAT_HOOK_COUNT
#define SAT_COUNT_TEXT_(n) #n
#define SAT_COUNT_TEXT(n) SAT_COUNT_TEXT_(n)
#define SAT_VERSION "saturn kit 1\nhook_count: " SAT_COUNT_TEXT(SAT_HOOK_COUNT) "\npatch_count: " SAT_COUNT_TEXT(SAT_PATCH_COUNT)
#else
#define SAT_VERSION "saturn kit 1"
#endif

static __inline void sat_native_start(void)
{
#ifdef SAT_NATIVE_COUNT
    port_log("native_c: %u compiled native functions, hook_count %u\n", (u32)SAT_NATIVE_COUNT, (u32)SAT_HOOK_COUNT);
#endif
#ifdef SAT_NATIVE_ON_INIT
    SAT_NATIVE_ON_INIT();
#endif
}

static __inline void sat_native_reset(void)
{
#ifdef SAT_NATIVE_ON_RESET
    SAT_NATIVE_ON_RESET();
#endif
}
#endif
