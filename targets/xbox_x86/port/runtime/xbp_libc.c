/* Host answers for the C runtime and XAPI leaf functions the translator refuses (XBP_ROLE_LIBC; the table's purge
 * field holds the operation). libmatch names them in every title (LIBCMT and XAPILIB are linked by all), so this is
 * console-wide: memmove's jump tables, the 64-bit divide helpers' rcr and shrd, rdtsc. Each answer matches the
 * library's contract (registers out, the bytes it pops) and its translated body takes over when the translator learns
 * the instruction, except for the operations listed in HOST_ALWAYS (xbp_libc_ops.py).
 *
 * Nearest existing: runtime/xbp_hle.c (the hardware libraries' cut, answered as a device) - these are plain code with a
 * fixed result, so they keep their own switch and stay out of XBP_RUN's families. */
#include <windows.h>
#include <string.h>
#include "xbp.h"
#include "base.h"
extern u64 xbp_qpc_last; /* xbp_cpu.c: part of the machine, rewound with the TSC */

#define A(i) rd32(c->esp + 4u + 4u * (i))

static void copy(u32 dst, u32 src, u32 n)
{
    u8 *d = xbp_ram(dst, n), *s = xbp_ram(src, n);
    if (!n) return;
    if (d && s) {
        xbp_dirty(d, n); memmove(d, s, n);
        return;
    }
    if (dst <= src || dst >= src + n)
        for (u32 i = 0; i < n; i++) wr8(dst + i, (u8)rd8(src + i));
    else
        for (u32 i = n; i-- > 0;) wr8(dst + i, (u8)rd8(src + i));
}

static u32 fill(u32 dst, u32 value, u32 n)
{
    u8 *d = n ? xbp_ram(dst, n) : NULL;
    if (d) {
        xbp_dirty(d, n);
        memset(d, (int)(value & 255u), n);
    } else for (u32 i = 0; i < n; ++i) wr8(dst + i, (u8)value);
    return dst;
}

/* Never borrow through the end of a string's last mapped page. */
static u32 length(u32 a)
{
    for (u32 n = 0;;) {
        u32 span = 4096u - ((a + n) & 4095u);
        const u8 *s = xbp_ram(a + n, span);
        if (!s) {
            if (!rd8(a + n)) return n;
            ++n;
        } else {
            const u8 *end = memchr(s, 0, span);
            if (end) return n + (u32)(end - s);
            n += span;
        }
    }
}

static u32 compare(u32 a, u32 b, u32 count, int string)
{
    for (u32 i = 0; i < count; ++i) {
        u32 x = rd8(a + i), y = rd8(b + i);
        if (x != y) return x > y ? 1u : ~0u;
        if (string && !x) break;
    }
    return 0;
}

static u32 find(u32 hay, u32 needle)
{
    u32 nl = 0;
    while (rd8(needle + nl)) nl++;
    for (u32 h = hay;; h++) {
        u32 k = 0;
        while (k < nl && rd8(h + k) == rd8(needle + k)) k++;
        if (k == nl) return h;
        if (!rd8(h)) return 0;
    }
}

static u64 q(XbCpu *c, u32 i) { return (u64)A(i) | (u64)A(i + 1u) << 32; }
static void out64(XbCpu *c, u64 v) { c->eax = (u32)v, c->edx = (u32)(v >> 32); }

static u64 shift(XbCpu *c, int arith)
{
    u64 v = (u64)c->eax | (u64)c->edx << 32;
    u32 n = c->ecx & 0xFFu;
    if (n >= 64u) return arith && (s64)v < 0 ? ~0ull : 0;
    return arith ? (u64)((s64)v >> n) : v >> n;
}

static void divide(XbCpu *c, u32 op, u32 at)
{
    u64 a = q(c, 0), b = q(c, 2);
    if (!b) xb_divide_fault(c, at);
    if (a == (1ull << 63) && b == ~0ull && (op == XBP_LIBC_ALLDIV || op == XBP_LIBC_ALLREM)) {
        out64(c, op == XBP_LIBC_ALLDIV ? a : 0);
        return;
    }
    switch (op) {
    case XBP_LIBC_ALLDIV: out64(c, (u64)((s64)a / (s64)b)); break;
    case XBP_LIBC_ALLREM: out64(c, (u64)((s64)a % (s64)b)); break;
    case XBP_LIBC_AULLDIV: out64(c, a / b); break;
    case XBP_LIBC_AULLREM: out64(c, a % b); break;
    default: out64(c, a / b), c->ecx = (u32)(a % b), c->ebx = (u32)((a % b) >> 32); break; /* __aulldvrm */
    }
}

/* XAPI lstrcpynA catches an access violation and returns NULL. Its
 * exception handler is outside the translated control flow. */
static u32 lstrcpyn_a(u32 dst, u32 src, u32 count)
{
    if (!count) return dst;
    for (u32 i = 0; i < count; ++i) {
        const u8 *s = xbp_ram(src + i, 1);
        if (!s || !xbp_ram(dst + i, 1)) return 0;
        u8 ch = *s;
        wr8(dst + i, ch);
        if (!ch) return dst;
    }
    wr8(dst + count - 1u, 0);
    return dst;
}

static u32 s_count[XBP_LIBC_COUNT];

void xbp_libc(const XbpFn *f, XbCpu *c)
{
    u32 op = f->purge < XBP_LIBC_COUNT ? f->purge : 0, pop = 0;
    char s[512];
    if (!s_count[op]++) port_log("libc: first %s (host)\n", f->name ? f->name : "?");
    switch (op) {
    case XBP_LIBC_MEMMOVE: {
        u32 dst = A(0);
        copy(dst, A(1), A(2)), c->eax = dst;
        break;
    }
    case XBP_LIBC_MEMSET: c->eax = fill(A(0), A(1), A(2)); break;
    case XBP_LIBC_STRLEN: c->eax = length(A(0)); break;
    case XBP_LIBC_MEMCMP: case XBP_LIBC_STRCMP: case XBP_LIBC_STRNCMP:
        c->eax = compare(A(0), A(1), op == XBP_LIBC_STRCMP ? ~0u : A(2), op != XBP_LIBC_MEMCMP);
        break;
    case XBP_LIBC_STRCPY: {
        u32 d = A(0), sp = A(1), i = 0;
        for (u8 b; (b = (u8)rd8(sp + i)) != 0; i++) wr8(d + i, b);
        wr8(d + i, 0), c->eax = d;
        break;
    }
    case XBP_LIBC_LSTRCPYNA: c->eax = lstrcpyn_a(A(0), A(1), A(2)), pop = 12u; break;
    case XBP_LIBC_STRSTR: c->eax = find(A(0), A(1)); break;
    case XBP_LIBC_ALLDIV: case XBP_LIBC_ALLREM: case XBP_LIBC_AULLDIV: case XBP_LIBC_AULLREM: case XBP_LIBC_AULLDVRM:
        divide(c, op, f->addr), pop = 16u;
        break;
    case XBP_LIBC_AULLSHR: out64(c, shift(c, 0)); break;
    case XBP_LIBC_ALLSHR: out64(c, shift(c, 1)); break;
    case XBP_LIBC_QPC: {                                      /* QueryPerformanceCounter(LARGE_INTEGER *): rdtsc, 733 MHz */
        u64 t = xbp_rate_fine ? xbp_now_us() * 733333ull / 1000u : xbp_now_ms() * 733333ull;
        if (xbp_rate_fine) xbp_qpc_last = t; /* a flip back from microseconds never steps it back (under 1 ms) */
        else if (xbp_qpc_last && t < xbp_qpc_last && xbp_qpc_last - t < 733333u) t = xbp_qpc_last;
        wr32(A(0), (u32)t), wr32(A(0) + 4u, (u32)(t >> 32)), c->eax = 1u, pop = 4u;
        break;
    }
    case XBP_LIBC_OUTPUT: c->eax = (u32)xbp_libc_output(c, A(0), A(1), A(2), 0); break;
    case XBP_LIBC_WOUTPUT: c->eax = (u32)xbp_libc_output(c, A(0), A(1), A(2), 1); break;
    case XBP_LIBC_LONGJMP: xbp_longjmp(c);
    case XBP_LIBC_LAUNCH: {
        /* XLaunchNewImage[A](path, data). An external XBE has no translated
         * code here, even if the file exists on disc. Return before XAPI
         * prepares a launch page and calls the non-returning firmware API. */
        u32 path = A(0);
        int len = xbp_gstr(path, s, sizeof s);
        /* A null path requests the dashboard. Keep the original same-image
         * route too: an add-on may handle its launch page before reboot. */
        if (f->fn && (!path || (!_stricmp(s, "D:\\default.xbe") && xbp_ram(path, (u32)len + 1u)))) {
            f->fn(c);
            return; /* guest ret 8 already consumed the return address and arguments */
        }
        c->eax = !_strnicmp(s, "D:\\", 3) ? ERROR_FILE_NOT_FOUND : ERROR_INVALID_PARAMETER;
        port_log("xbox: XLaunchNewImage(%s) refused, error %u\n", s, c->eax);
        pop = 8u;
        break;
    }
    case XBP_LIBC_DEBUGSTR: xbp_gstr(A(0), s, sizeof s), port_log("debug: %s", s), pop = 4u; break;
    default: xbp_stop("libc", "a C runtime role the kit has no answer for", f->addr);
    }
    c->esp += 4u + pop;
}

void xbp_libc_report(void)
{
    u32 n = 0;
    for (u32 i = 1; i < XBP_LIBC_COUNT; i++) n += s_count[i];
    port_log("libc host calls: %u\n", n);
}
