/* The rest of tx_rt.c (which includes this once): a call whose target is a constant in the judged text, made by the caller's own
 * generated glue (port/tools/tx_direct.py) as
 *     if (port_tx_open(target, port_tx_g_TARGET, a, &c)) { port_tx_g_TARGET(a, &c.o); port_tx_close(target, a, &c); }
 * and else as tc_call. Between them the two do what call and call_target do for a target whose glue the table names, in
 * that order, without looking the target up: a call that anything watches (the profiler, the sampler, an observer,
 * modelled devices), one into an overlay's ranges and one to a function without glue is left to tc_call. */
#include <emmintrin.h>

#define COPY16(to, from) _mm_storeu_si128((__m128i *)(to), _mm_loadu_si128((const __m128i *)(from)))

/* What port_tx_g_ADDR links to when ADDR has no glue (txcall_index.c's /alternatename): never called. */
void port_tx_no_glue(const PortTcArgs *a, PortTcRet *o)
{
    (void)a, (void)o;
    port_exit("tx: a direct call to a function without glue", 3);
}

int port_tx_open(uint32_t target, PortTcGlue glue, const PortTcArgs *a, PortTxCall *c)
{
    if (glue == port_tx_no_glue || g_prof_on || g_perf_on || dc_observers || dc_devices_active || !overlay_outside(target))
        return 0;
    c->seq = ++port_tx_call_seq;
    work_add(WC_GUEST_CALLS, 1);
    c->o.r0 = 0;
    c->o.fr0 = 0.0f;
    if (!port_tx_whole) {
        COPY16(port_sh4_fr + 4, a->fr);
        COPY16(port_sh4_fr + 8, a->fr + 4);
    }
    COPY16(port_sh4_ro, a->r);
    COPY16(port_sh4_lo, a->rlo);
    COPY16(g_rlo, a->rlo);
    COPY16(g_slo, a->s);
    COPY16(g_slo + 4, a->s + 4);
    g_slo_set = 1;
    c->delta = tx_ovl_delta;
    return 1;
}

void port_tx_close(uint32_t target, const PortTcArgs *a, PortTxCall *c)
{
    tx_ovl_delta = c->delta;
    _mm_storeu_si128((__m128i *)g_rlo, _mm_setzero_si128());
    g_slo_set = 0;
    port_sh4_lo[0] = c->o.r0;
    port_tx_poll_call(target, a, &c->o, c->seq);
    g_last = c->o;
}
