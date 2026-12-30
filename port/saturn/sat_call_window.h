/* Private to sat_call.c: a call whose stack words are still only in guest memory (targets/saturn_sh2/port/sat_window.h).
 * Nothing may write guest memory or run the other CPU between the mark and the callee while the words stay there, and
 * nothing may read TcArgs.s: whatever could makes the call read them first, so it sees what it always did.
 * Nearest existing: sat_call_cpu.h - lookup and scheduling, which know nothing of a call's arguments. */
#include "lockstep_vb.h"
#include "../../targets/saturn_sh2/port/sat_window.h"

enum { ARGS_NONE, ARGS_WRITE, ARGS_JUMP, ARGS_IN_PLACE }; /* run_frame's stack_args */

u32 sat_window_sp;
void sat_window_read(TcArgs *a, u32 sp) { for (u32 i = 0; i < 8u; i++) a->s[i] = rd32(sp + 4u * i); }
void sat_window_copy(TcArgs *a, u32 sp) { for (u32 i = 0; i < 8u; i++) a->s[i] = sat_peek32(sp + 4u * i); }

static __inline u32 window_take(void)
{
    u32 sp = sat_window_sp;
    sat_window_sp = 0;
    return sp;
}

/* the arguments with their stack words read, as the caller's own reads would have left them */
static const TcArgs *window_fill(TcArgs *full, const TcArgs *a, u32 *win)
{
    *full = *a;
    sat_window_copy(full, *win);
    *win = 0;
    return full;
}

/* before the function is looked up: a save point, or this call's turn for interrupts and the other CPU (call_tick) */
static __inline int window_early(int quiet)
{
    return save_state_pending || (!quiet && ((cur->calls + 1u) & 0xfffu) == 0);
}

/* before the function runs: a trace, a check, a guest task's kept arguments, or a hook that sees or changes them */
static __inline int window_wanted(const SatFn *f)
{
    if (g_trace | g_trace_vb | g_trace_from | (u32)(sat_fallback_on == 2)) return 1;
    if (sat_task_flags && sat_task_flags[f - sat_fns]) return 1;
#if defined(PORT_LUA_MODS)
    (void)f;
    return 1;
#else
#if SAT_CALL_HOOKS
    if (sat_menus_on | sat_team_on | sat_level_on | sat_heads_on) return 1;
    if (f->addr == sat_logo_fn || f->addr == sat_movie_fn || f->addr == autoload_fn || f->addr == port_twin_fn) return 1;
#endif
    return lsv_hook != 0;
#endif
}
