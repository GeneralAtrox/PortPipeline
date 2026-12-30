/* Shared by session_option and standalone storage units. Only the enabled
 * branch evaluates arguments. Paths from fixed-width guest fields are bounded. */
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>

#ifdef _MSC_VER
__declspec(selectany) FILE *port_save_trace = NULL;
#else
__attribute__((weak)) FILE *port_save_trace = NULL;
#endif

static inline int save_trace_open(const char *path)
{
    if (!path || !*path || port_save_trace) return 0;
#ifdef _MSC_VER
    if (fopen_s(&port_save_trace, path, "wb")) return 0;
#else
    port_save_trace = fopen(path, "wb");
#endif
    return port_save_trace != NULL;
}

static inline void save_trace_quote(char *out, const char *src, size_t width)
{
    while (src && width-- && *src) {
        unsigned c = (unsigned char)*src++;
        if (c < 32 || c > 126 || c == '"' || c == '\\') {
            snprintf(out, 7, "\\u%04x", c);
            out += 6;
        } else *out++ = (char)c;
    }
    *out = 0;
}

/* extra is a literal format for numeric fields. Never record host pointers,
 * clock values, keys or data buffers. A single stdio call serializes writers. */
static inline void save_trace_emit(const char *console, const char *op, const char *path,
                                   size_t width, unsigned guest, uint64_t at, unsigned size,
                                   const char *extra, ...)
{
    char name[6 * 512 + 1], fields[1024];
    va_list ap;
    save_trace_quote(name, path, width > 512 ? 512 : width);
    va_start(ap, extra);
    int n = vsnprintf(fields, sizeof fields, extra, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= sizeof fields) return;
    fprintf(port_save_trace, "{\"console\":\"%s\",\"op\":\"%s\",\"path\":\"%s\","
            "\"guest_buf\":%u,\"offset\":%llu,\"size\":%u,\"extra\":{%s}}\n",
            console, op, name, guest, (unsigned long long)at, size, fields);
    fflush(port_save_trace);
}

#define SAVE_TRACE(...) do { if (port_save_trace) save_trace_emit(__VA_ARGS__); } while (0)
#define SAVE_BYTE(system, kind, off, oldval, newval, pc) \
    SAVE_TRACE(system, "write", kind, 512, 0, off, 1, \
               "\"old_byte\":%u,\"new_byte\":%u,\"guest_pc\":%u", \
               (unsigned)(oldval), (unsigned)(newval), (unsigned)(pc))
