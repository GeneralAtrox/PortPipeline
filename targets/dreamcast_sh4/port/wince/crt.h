/* Startup services used by the Windows CE SH-4 CRT. Only the fixed local
 * allocations and ASCII conversions seen at process start are supported. */
#ifndef DC_CE_CRT_H
#define DC_CE_CRT_H

static void *ce_span(u32 a, u32 n)
{
    if (a - 0x10000u < 0xff0000u) a += GUEST_RAM_BASE;
    if (a < GUEST_RAM_BASE && n && n <= guest_rf_stack_span(a)) return (void *)(uintptr_t)a;
    if (a - GUEST_RAM_BASE >= GUEST_RAM_SIZE || n > GUEST_RAM_SIZE - (a - GUEST_RAM_BASE)) {
        port_log("Windows CE: invalid guest range %08x + %u\n", a, n);
        port_exit("bad Windows CE address", PORT_EXIT_FAILED);
        return NULL;
    }
    return (void *)(uintptr_t)a;
}

static u32 local_next = (0x10000u + CE_SIZE + 4095u) & ~4095u;
static u32 local_end = GUEST_RAM_SIZE;
static u32 local_size(u32 p)
{
    if (p < 0x10000u + CE_SIZE + 4u || p >= local_next) return 0;
    u32 size;
    memcpy(&size, ce_span(p - 4u, 4), 4);
    return size <= local_next - p ? size : 0;
}

static u32 local_resize(u32 p, u32 n, u32 flags)
{
    u32 old = local_size(p);
    if ((p && !old) || !n || n > GUEST_RAM_SIZE - 16u) return 0;
    if (n <= old) return p;
    u32 base = (local_next + 15u) & ~7u;
    if (p && p + old == local_next && n <= local_end - p) base = p;
    else if (p && !(flags & LMEM_MOVEABLE)) return 0;
    if (base >= local_end || n > local_end - base) return 0;
    if (p && base != p) memcpy(ce_span(base, old), ce_span(p, old), old);
    if (flags & LMEM_ZEROINIT) memset(ce_span(base + old, n - old), 0, n - old);
    memcpy(ce_span(base - 4u, 4), &n, 4);
    local_next = base + n;
    return base;
}

static u32 ce_wide_to_ascii(u32 dst, u32 src, u32 count)
{
    for (u32 i = 0; !dst || i < count; i++) {
        u16 ch;
        memcpy(&ch, ce_span(src + 2u * i, 2), 2);
        if (ch > 127) return UINT32_MAX;
        if (dst) *(u8 *)ce_span(dst + i, 1) = (u8)ch;
        if (!ch) return i;
    }
    return count;
}

#include "display.h"
#include "devices.h"
#include "pages.h"

static u32 ce_random = 1;

/* The process has a private heap in addition to the CRT's local blocks.
 * Reserve it at the high end of user RAM, so neither allocator can
 * overwrite the other's blocks. Only return CE offsets to the guest. */
static Heap ce_heap;
#define CE_HEAP_HANDLE 0x104u

static u32 private_heap(const CeImport *imp, const PortTcArgs *args)
{
    const u32 *r = args->r;
    if (!strcmp(imp->name, "ord_44")) { /* HeapCreate */
        if (r[0] || ce_heap.first || !r[1] || r[2]) return unsupported(imp, args);
        if (r[1] > local_end - local_next) return 0;
        u32 start = (local_end - r[1]) & ~(HEAP_ALIGN - 1u);
        if (start < local_next) return 0;
        heap_init(&ce_heap, "Windows CE heap", ce_span(start, local_end - start), local_end - start);
        local_end = start;
        return CE_HEAP_HANDLE;
    }
    if (r[0] != CE_HEAP_HANDLE || !ce_heap.first) return 0;
    if (!strcmp(imp->name, "ord_45")) { /* HeapDestroy */
        heap_finish(&ce_heap);
        local_end = GUEST_RAM_SIZE;
        return TRUE;
    }
    if (!strcmp(imp->name, "ord_46")) { /* HeapAlloc */
        if (r[1] & ~(HEAP_ZERO_MEMORY | HEAP_NO_SERIALIZE)) return unsupported(imp, args);
        if (r[2] > GUEST_RAM_SIZE - local_end) return 0;
        void *block = heap_alloc(&ce_heap, r[2] ? r[2] : 1u);
        if (!block) return 0;
        if (r[1] & HEAP_ZERO_MEMORY) memset(block, 0, r[2]);
        return (u32)(uintptr_t)block - GUEST_RAM_BASE;
    }
    if (r[2] < local_end + HEAP_ALIGN || r[2] >= GUEST_RAM_SIZE) return FALSE;
    return (u32)heap_free(&ce_heap, ce_span(r[2], 1));
}

/* Validate the terminator before giving a guest string to the host CRT. */
static const char *ce_string(u32 address)
{
    const char *p = ce_span(address, 1);
    u32 a = (u32)(uintptr_t)p;
    size_t left = a < GUEST_RAM_BASE ? guest_rf_stack_span(a) : GUEST_RAM_SIZE - (a - GUEST_RAM_BASE);
    if (!memchr(p, 0, left)) port_exit("unterminated Windows CE string", PORT_EXIT_FAILED);
    return p;
}

static u32 ce_wide_compare(u32 a, u32 b, u32 count)
{
    /* The CE CRT starts in the C locale. */
    while (count--) {
        u32 x = *(const u16 *)ce_span(a, 2), y = *(const u16 *)ce_span(b, 2);
        if (x >= 'A' && x <= 'Z') x += 'a' - 'A';
        if (y >= 'A' && y <= 'Z') y += 'a' - 'A';
        if (x != y || !x) return x - y;
        a += 2;
        b += 2;
    }
    return 0;
}

/* The CE CRT's path formatting uses 32-bit arguments in the two
 * remaining registers and then the caller's argument area. Never use
 * a guest-supplied format string as a host printf format. */
static u32 format_arg(const PortTcArgs *args, int list, u32 arg)
{
    if (list) return *(u32 *)ce_span(args->r[2] + 4u * (arg - 2u), 4);
    if (arg < 4) return args->r[arg];
    if (arg < 8) return args->s[arg];
    return port_tx_stack_word(args, arg * 4u);
}

static u32 format_ascii(const CeImport *imp, const PortTcArgs *args, int list)
{
    const u32 *r = args->r;
    const char *fmt = ce_string(r[1]);
    u32 n = 0, arg = 2;
    for (; *fmt; fmt++) {
        if (*fmt != '%' || fmt[1] == '%') {
            *(u8 *)ce_span(r[0] + n++, 1) = (u8)*fmt;
            if (*fmt == '%') fmt++;
            continue;
        }
        fmt++;
        int zero = *fmt == '0', width = 0;
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt++ - '0');
            if (width > 64) return unsupported(imp, args);
        }
        int precision = 6;
        if (*fmt == '.') {
            fmt++;
            precision = 0;
            while (*fmt >= '0' && *fmt <= '9') {
                precision = precision * 10 + (*fmt++ - '0');
                if (precision > 32) return unsupported(imp, args);
            }
            if (*fmt != 'f') return unsupported(imp, args);
        }
        u32 value = format_arg(args, list, arg++);
        char buf[360];
        const char *part = buf;
        switch (*fmt) {
        case 'f': {
            /* SH-4 varargs carry the promoted double low word first. */
            u32 words[2] = {value, format_arg(args, list, arg++)};
            double number;
            memcpy(&number, words, sizeof number);
            sprintf_s(buf, sizeof buf, zero ? "%0*.*f" : "%*.*f", width, precision, number);
            break;
        }
        case 's':
            if (width) return unsupported(imp, args);
            part = ce_string(value);
            break;
        case 'd': case 'i': sprintf_s(buf, sizeof buf, zero ? "%0*d" : "%*d", width, (s32)value); break;
        case 'u': sprintf_s(buf, sizeof buf, zero ? "%0*u" : "%*u", width, value); break;
        case 'x': sprintf_s(buf, sizeof buf, zero ? "%0*x" : "%*x", width, value); break;
        case 'X': sprintf_s(buf, sizeof buf, zero ? "%0*X" : "%*X", width, value); break;
        default:
            port_log("Windows CE: unsupported format %.80s\n", ce_string(r[1]));
            return unsupported(imp, args);
        }
        u32 len = (u32)strlen(part);
        if (len) memmove(ce_span(r[0] + n, len), part, len);
        n += len;
    }
    *(u8 *)ce_span(r[0] + n, 1) = 0;
    return n;
}

#include "scan.h"
#include "ce_math.h"

static u32 core_call(const CeImport *imp, const PortTcArgs *args)
{
    const u32 *r = args->r;
    const char *name = imp->name;
    if (!strcmp(name, "ord_524") || !strcmp(name, "ord_525")) return ce_pages(imp, args);
    if (!strcmp(name, "ord_719")) return format_ascii(imp, args, 0);
    if (!strcmp(name, "ord_653")) return scan_ascii(imp, args);
    if (!strcmp(name, "ord_993")) return (u32)strtol(ce_string(r[0]), NULL, 10);
    if (!strcmp(name, "ord_1146")) return format_ascii(imp, args, 1);
    if (!strcmp(name, "ord_1090")) return r[0] >= 'A' && r[0] <= 'Z' ? r[0] + 32 : r[0];
    if (!strcmp(name, "ord_1091")) return r[0] >= 'a' && r[0] <= 'z' ? r[0] - 32 : r[0];
    if (!strcmp(name, "ord_44") || !strcmp(name, "ord_45") ||
        !strcmp(name, "ord_46") || !strcmp(name, "ord_49")) return private_heap(imp, args);
    if (!strcmp(name, "ord_1068")) return (u32)strlen(ce_string(r[0]));
    if (!strcmp(name, "ord_1072") || !strcmp(name, "ord_1064")) { /* strstr, strchr */
        const char *s = ce_string(r[0]);
        const char *match = !strcmp(name, "ord_1072") ? strstr(s, ce_string(r[1])) : strchr(s, (int)r[1]);
        return match ? r[0] + (u32)(match - s) : 0;
    }
    if (!strcmp(name, "ord_1066") || !strcmp(name, "ord_1063")) { /* strcpy, strcat */
        u32 offset = !strcmp(name, "ord_1063") ? (u32)strlen(ce_string(r[0])) : 0;
        const char *source = ce_string(r[1]);
        u32 count = (u32)strlen(source) + 1u;
        memmove(ce_span(r[0] + offset, count), source, count);
        return r[0];
    }
    if (!strcmp(name, "ord_1065")) return (u32)strcmp(ce_string(r[0]), ce_string(r[1]));
    if (!strcmp(name, "ord_1070")) { /* strncmp */
        for (u32 i = 0; i < r[2]; i++) {
            u32 x = *(const u8 *)ce_span(r[0] + i, 1), y = *(const u8 *)ce_span(r[1] + i, 1);
            if (x != y || !x) return x - y;
        }
        return 0;
    }
    if (!strcmp(name, "ord_1043")) {
        if (!r[2]) return 0;
        return (u32)memcmp(ce_span(r[0], r[2]), ce_span(r[1], r[2]), r[2]);
    }
    if (!strcmp(name, "ord_230")) return ce_wide_compare(r[0], r[1], UINT32_MAX);
    if (!strcmp(name, "ord_229")) return ce_wide_compare(r[0], r[1], r[2]);
    if (!strcmp(name, "ord_535")) return (u32)dc_game_ticks(1000);
    if (!strcmp(name, "ord_538") || !strcmp(name, "ord_539")) {
        /* QueryPerformanceCounter and QueryPerformanceFrequency share
         * the process clock. A microsecond timebase fits in 64 bits. */
        uint64_t value = !strcmp(name, "ord_538") ? dc_game_ticks(1000000) : 1000000u;
        memcpy(ce_span(r[0], sizeof value), &value, sizeof value);
        return TRUE;
    }
    if (!strcmp(name, "ord_61") || !strcmp(name, "ord_63")) { /* wcscpy, wcslen */
        int copy = !strcmp(name, "ord_61");
        u32 src = copy ? r[1] : r[0];
        u32 n = 0;
        while (*(const u16 *)ce_span(src + 2u * n, 2)) n++;
        if (copy) {
            u32 bytes = 2u * (n + 1u);
            memmove(ce_span(r[0], bytes), ce_span(src, bytes), bytes);
            return r[0];
        }
        return n;
    }
    if (!strcmp(name, "ord_1041") || !strcmp(name, "ord_1095")) /* malloc, operator new */
        return crt_block(0, r[0] ? r[0] : 1u);
    if (!strcmp(name, "ord_1018") || !strcmp(name, "ord_1094")) return crt_block(r[0], 0);
    if (!strcmp(name, "ord_1054")) return crt_block(r[0], r[1]);
    if (!strcmp(name, "ord_1071")) { /* strncpy, including zero padding */
        if (r[2]) {
            u8 *dst = ce_span(r[0], r[2]);
            for (u32 i = 0; i < r[2]; i++) {
                dst[i] = *(const u8 *)ce_span(r[1] + i, 1);
                if (!dst[i]) {
                    memset(dst + i, 0, r[2] - i);
                    break;
                }
            }
        }
        return r[0];
    }
    if (!strcmp(name, "ord_95")) return register_class(r[0]);
    if (!strcmp(name, "ord_864") || !strcmp(name, "ord_861") ||
        !strcmp(name, "ord_866")) return message_call(imp, args);
    if (!strcmp(name, "ord_246")) return create_window(args);
    if (!strcmp(name, "ord_271")) return created && r[0] == CE_WINDOW; /* IsWindow */
    if (!strcmp(name, "ord_248") || !strcmp(name, "ord_249")) return window_rect(r[0], r[1]);
    if (!strcmp(name, "ord_266")) return show_window(r[0], r[1]);
    if (!strcmp(name, "ord_267")) return created && r[0] == CE_WINDOW; /* no dirty GDI region */
    if (!strcmp(name, "ord_264")) return default_proc(imp, args);
    if (!strcmp(name, "ord_75")) return ce_wide_to_ascii(r[0], r[1], r[2]); /* wcstombs */
    if (!strcmp(name, "ord_33") && !(r[0] & ~0x40u)) return local_resize(0, r[1], r[0]); /* LocalAlloc */
    if (!strcmp(name, "ord_34") && !(r[2] & ~0x42u)) return local_resize(r[0], r[1], r[2]); /* LocalReAlloc */
    if (!strcmp(name, "ord_35")) return local_size(r[0]); /* LocalSize */
    if (!strcmp(name, "ord_988")) return (s32)r[0] < 0 ? 0u - r[0] : r[0]; /* abs */
    if (!strcmp(name, "ord_2002") && r[1]) return r[0] / r[1]; /* _divlu */
    if (!strcmp(name, "ord_2001") && r[1]) return (u32)((int64_t)(s32)r[0] / (s32)r[1]);
    if (!strcmp(name, "ord_2005") && r[1]) return (u32)((int64_t)(s32)r[0] % (s32)r[1]);
    if (!strcmp(name, "ord_1061")) { ce_random = r[0]; return 0; } /* srand */
    if (!strcmp(name, "ord_1053")) { /* rand */
        ce_random = ce_random * 214013u + 2531011u;
        return (ce_random >> 16) & 32767u;
    }
    if (!strcmp(name, "ord_1047")) { /* memset */
        if (r[2]) memset(ce_span(r[0], r[2]), (int)r[1], r[2]);
        return r[0];
    }
    if (!strcmp(name, "ord_1044") || !strcmp(name, "ord_1046")) { /* memcpy, memmove */
        if (r[2]) memmove(ce_span(r[0], r[2]), ce_span(r[1], r[2]), r[2]);
        return r[0];
    }
    if (!strcmp(name, "ord_56")) { /* wsprintfW: literal prefix and one %04X */
        const wchar_t *fmt = ce_span(r[1], 2);
        u32 i = 0;
        while (i < 64 && *(wchar_t *)ce_span(r[1] + i * 2, 2) != L'%') {
            if (!fmt[i]) return unsupported(imp, args);
            i++;
        }
        if (i < 64 && !memcmp(ce_span(r[1] + 2*i, 10), L"%04X", 10)) {
            wchar_t digits[9];
            int len = swprintf_s(digits, _countof(digits), L"%04X", r[2]);
            wchar_t *dst = ce_span(r[0], (i + (u32)len + 1u) * 2u);
            memcpy(dst, fmt, i * 2);
            memcpy(dst + i, digits, ((u32)len + 1u) * 2u);
            return i + (u32)len;
        }
    }
    u32 result;
    if (ce_math(name, args, &result)) return result;
    return device_call(imp, args);
}
#endif
