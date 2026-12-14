/* Viva Pinata retail movie event callback. The movie can be detached while
 * the worker queries its status (82537a48). At the handoff to the garden,
 * 821bcbb0 then rereads a cleared binding and loads the pending flag at 4.
 * Treat a changed binding like the existing detached case at entry. Keep
 * the original callback available through gen_xbox.py's native.json route.
 *
 * The project port compiles this file via ../games/viva_pinata/xb_movie.h
 * on the kit runtime include path, with 821bcbb0 listed in native.json. */
#include <stdlib.h>
#include <string.h>
#include "tc_rt.h"

extern __declspec(thread) u32 tc_sp;

#define MOVIE_PARAMS u64 context, u64 event, u64 r5, u64 r6, u64 r7, u64 r8, u64 r9, \
    f64 f1, f64 f2, f64 f3, f64 f4, f64 f5, f64 f6, f64 f7, f64 f8, f64 f9, f64 f10, f64 f11, f64 f12, f64 f13
u64 fn_821bcbb0_tx(MOVIE_PARAMS);

static u64 movie_call(u32 target, TcArgs *args, u32 sp, u32 r12)
{
    for (unsigned i = 0; i < 8; ++i) args->s[i] = rd64(sp + 0x50 + 8 * i);
    args->sp[0] = sp;
    args->r12[0] = r12;
    return tc_call(target, args);
}

u64 fn_821bcbb0(MOVIE_PARAMS)
{
    const char *mode = getenv("XB_NATIVE_821BCBB0");
    if (mode && !strcmp(mode, "0"))
        return fn_821bcbb0_tx(context, event, r5, r6, r7, r8, r9, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13);

    u32 sp = tc_sp - 0x70, slot = (u32)context;
    wr32(sp + 0x68, 0x700ff000u);
    wr64(sp + 0x58, 0);
    wr64(sp + 0x60, 0);
    wr32(sp, tc_sp);
    if (!slot) return context;
    u32 binding = rd32(slot + 4);
    if (!binding) return context;
    u32 owner = rd32(slot);
    if (!owner) return context;

    TcArgs args = {{0, event, r5, r6, r7, r8, r9, 0},
                   {f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13}};
    u64 result = rd32(binding + 12);
    if (result) {
        args.r[0] = result;
        args.r[1] = sp + 0x50;
        args.r[7] = owner;
        result = movie_call(0x82537a48u, &args, sp, 0x700ff000u);
        if (rd32(slot + 4) != binding || rd32(slot) != owner) return result;
        memset(&args, 0, sizeof args);
        args.f[0] = tc_lastf();
    } else {
        wr32(sp + 0x50, 1);
    }

    switch (rd32(sp + 0x50)) {
    case 1:
    case 7:
        if (rd32(binding + 4)) {
            wr32(binding + 4, 0);
            u32 notify = rd32(slot + 8);
            if (notify) {
                args.r[0] = rd32(slot + 12);
                result = movie_call(notify, &args, sp, 0x821bcc30u);
            }
        }
        break;
    case 3:
        if (rd32(binding)) {
            wr32(binding, 0);
            args.r[0] = rd32(owner);
            args.r[1] = 0x0b0b0b0bu;
            args.r[2] = 0;
            result = movie_call(0x824bf760u, &args, sp, 0x821bcc30u);
            if (rd32(slot + 4) != binding || rd32(slot) != owner) return result;
        }
        wr32(binding + 4, 1);
        break;
    case 4:
    case 5:
        wr32(binding + 4, 0);
        break;
    }
    return result;
}
#undef MOVIE_PARAMS

void xg_821bcbb0(const u64 *r, const f64 *f, u64 *out_r3, f64 *out_f1)
{
    (void)out_f1;
    *out_r3 = fn_821bcbb0(r[0], r[1], r[2], r[3], r[4], r[5], r[6],
        f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], f[10], f[11], f[12]);
}
