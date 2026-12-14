/* Forced after tc_rt_inline.h only for translated Windows CE executable bodies.
 * Keep pointer values in user form until an access or an indirect branch. */
#ifndef DC_CE_WINDOW_H
#define DC_CE_WINDOW_H
#ifndef PORT_TX_TC_RT_INLINE_H
#error Windows CE addressing requires the port translator runtime
#endif

static __forceinline u32 ce_address(u32 a)
{
    return a - 0x10000u < 0xff0000u ? a | 0x8c000000u : a;
}

u32 ce_call(u32 target, const TcArgs *args);
f32 ce_callf(u32 target, const TcArgs *args);

#define rd8(a) rd8(ce_address(a))
#define rd16(a) rd16(ce_address(a))
#define rd32(a) rd32(ce_address(a))
#define rdf32(a) rdf32(ce_address(a))
#define wr8(a, v) wr8(ce_address(a), (v))
#define wr16(a, v) wr16(ce_address(a), (v))
#define wr32(a, v) wr32(ce_address(a), (v))
#define wrf32(a, v) wrf32(ce_address(a), (v))
#define tc_call(a, args) ce_call(ce_address(a), (args))
#define tc_callf(a, args) ce_callf(ce_address(a), (args))
#endif
