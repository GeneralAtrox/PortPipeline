/* XB_CALL_TABLE (on by default, =0 off) builds an immutable word-indexed table once. Zero means
 * unknown, the high bit marks a replacement range, otherwise store the
 * translated function index + 1. Unaligned or out-of-range calls still scan.
 * XB_CALL_TABLE=check compares every covered word with the original lookup. */
#ifndef XB_CALL_TABLE_H
#define XB_CALL_TABLE_H
#define XB_CT_BOUNDARY 0x80000000u
#define XB_CT_MAX (16u << 20)   /* entries: 64 MB, a 64 MB code range */

static u32 *s_ct, s_ct_lo, s_ct_n;
static volatile LONG s_ct_done;
static INIT_ONCE s_ct_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK call_table_make(PINIT_ONCE once, PVOID param, PVOID *context)
{
    const char *e = getenv("XB_CALL_TABLE");
    u32 lo, n, k;
    u64 a;
    unsigned i;
    u32 *t;
    (void)once, (void)param, (void)context;
    if ((e && e[0] == '0') || !xb_fn_count) goto done;
    lo = xb_fn_table[0].addr & ~3u;
    n = ((xb_fn_table[xb_fn_count - 1].addr - lo) >> 2) + 1u;
    if (n > XB_CT_MAX || (t = (u32 *)VirtualAlloc(NULL, (size_t)n * 4u, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)) == NULL) goto done;
    for (k = xb_fn_count; k-- > 0;)   /* find_fn returns the first equal entry */
        if (!(xb_fn_table[k].addr & 3u)) t[(xb_fn_table[k].addr - lo) >> 2] = k + 1u;
    for (i = xb_boundary_count; i-- > 0;) {   /* the lowest range last, so it is the one kept, as the scan's first match */
        u64 b = xb_boundary[i].lo > lo ? xb_boundary[i].lo : lo, end = (u64)lo + (u64)n * 4u;
        if ((u64)xb_boundary[i].hi < end) end = xb_boundary[i].hi;
        for (a = (b + 3u) & ~3ull; a < end; a += 4u) t[(a - lo) >> 2] = XB_CT_BOUNDARY | i;
    }
    if (e && !strcmp(e, "check")) {
        for (k = 0; k < n; ++k) {
            unsigned range = xb_boundary_count;
            const XbFn *fn = resolve_scan(lo + 4u * k, &range);
            u32 want = range < xb_boundary_count ? XB_CT_BOUNDARY | range : fn ? (u32)(fn - xb_fn_table) + 1u : 0;
            if (t[k] != want) xb_stop("call_table", "entry differs from scan", lo + 4u * k);
        }
        port_log("call table: %u words checked against scan\n", n);
    }
    port_log("call table: %u words at %08x\n", n, lo);
    s_ct_lo = lo, s_ct_n = n, s_ct = t;
done:
    InterlockedExchange(&s_ct_done, 1);
    return TRUE;
}

static const XbFn *resolve_fn(u32 target, unsigned *boundary)
{
    u32 d, v;
    if (!s_ct_done) InitOnceExecuteOnce(&s_ct_once, call_table_make, NULL, NULL);
    d = target - s_ct_lo;
    if (!s_ct || (target & 3u) || (d >> 2) >= s_ct_n) return resolve_scan(target, boundary);
    v = s_ct[d >> 2];
    if (v & XB_CT_BOUNDARY) {
        *boundary = v & ~XB_CT_BOUNDARY;
        return NULL;
    }
    return v ? &xb_fn_table[v - 1u] : NULL;
}
#endif
