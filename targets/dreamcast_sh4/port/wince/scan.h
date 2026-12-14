/* CE sscanf for the text resource tables. Decode the address of each
 * output argument from the SH-4 ABI. Suppressed fields consume no slot. */
#ifndef DC_CE_SCAN_H
#define DC_CE_SCAN_H
static u32 scan_ascii(const CeImport *imp, const PortTcArgs *args)
{
    const char *space = " \r\n\t\v\f";
    const char *src = ce_string(args->r[0]), *fmt = ce_string(args->r[1]);
    u32 done = 0;
    while (*fmt) {
        if (strchr(space, *fmt)) {
            src += strspn(src, space);
            fmt++;
            continue;
        }
        if (!*src) return done ? done : UINT32_MAX;
        if (*fmt != '%') {
            if (*src++ != *fmt++) break;
            continue;
        }
        fmt++;
        int skip = *fmt == '*';
        if (skip) fmt++;
        if (*fmt != '[') src += strspn(src, space);
        if (!*src) return done ? done : UINT32_MAX;
        u32 dst = 0;
        if (!skip) {
            u32 slot = done + 2;
            if (slot >= 32) return unsupported(imp, args);
            dst = slot < 4 ? args->r[slot] : slot < 8 ? args->s[slot] : port_tx_stack_word(args, slot * 4u);
        }
        if (*fmt == 'd') {
            char *end;
            long value = strtol(src, &end, 10);
            if (end == src) break;
            if (!skip) *(u32 *)ce_span(dst, 4) = (u32)value;
            src = end;
            fmt++;
        } else if (*fmt == 's' || (!strncmp(fmt, "[^", 2) && fmt[2] && fmt[3] == ']')) {
            const char *sep = *fmt == 's' ? NULL : strchr(src, fmt[2]);
            u32 n = (u32)(*fmt == 's' ? strcspn(src, space) : sep ? (size_t)(sep - src) : strlen(src));
            if (!n) break;
            if (!skip) {
                char *out = ce_span(dst, n + 1u);
                memmove(out, src, n);
                out[n] = 0;
            }
            src += n;
            fmt += *fmt == 's' ? 1 : 4;
        } else return unsupported(imp, args);
        if (!skip) done++;
    }
    return done;
}
#endif
