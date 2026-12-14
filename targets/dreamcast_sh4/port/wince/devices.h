/* In-process device and display configuration handles. No access to the
 * host registry or filesystem. Only a mounted Dreamcast disc is visible. */
#ifndef DC_CE_DEVICES_H
#define DC_CE_DEVICES_H
#include "gdi_int.h"
#define CE_CDROM 0x102u
#define CE_DISPLAY_KEY 0x103u

static int disc_opened, display_opened;
static struct {
    wchar_t name[64];
    u32 value;
} display_values[16];
static u32 value_count;

static int wide_equal(u32 address, const wchar_t *text)
{
    while (*text) {
        if (*text++ != *(wchar_t *)ce_span(address, 2)) return 0;
        address += 2;
    }
    return !*(wchar_t *)ce_span(address, 2);
}

#include "files.h"
#include "events.h"

static u32 device_call(const CeImport *imp, const PortTcArgs *args)
{
    const u32 *r = args->r, *extra = args->s + 4;
    const char *name = imp->name;
    if (!strcmp(name, "ord_492") || !strcmp(name, "ord_496") || !strcmp(name, "ord_6") ||
        (r[0] - CE_THREAD_BASE < _countof(workers) && (!strcmp(name, "ord_514") ||
         !strcmp(name, "ord_518") || !strcmp(name, "ord_553")))) return thread_call(imp, args);
    if (!strcmp(name, "ord_495") || (r[0] - CE_EVENT_BASE < _countof(events) &&
        (!strcmp(name, "ord_494") || !strcmp(name, "ord_497") || !strcmp(name, "ord_553"))))
        return event_call(imp, args);
    if (!strcmp(name, "ord_166")) return file_attributes(r[0]);
    if (!strcmp(name, "ord_516")) return ce_last_error;
    if (!strcmp(name, "ord_168") && wide_equal(r[0], L"\\Device\\CDROM0") &&
        r[1] == GENERIC_READ && extra[0] == OPEN_EXISTING) {
        if (disc_opened || !gdi_run_disc()) return UINT32_MAX;
        disc_opened = 1;
        port_log("Windows CE: opened mounted CDROM0 for reading\n");
        return CE_CDROM;
    }
    if (!strcmp(name, "ord_553") && r[0] == CE_CDROM && disc_opened) {
        disc_opened = 0;
        return TRUE;
    }
    if (!strcmp(name, "ord_461") && r[0] == 0x80000002u && wide_equal(r[1], L"DisplaySettings")) {
        if (display_opened) return ERROR_BUSY;
        *(u32 *)ce_span(extra[0], 4) = CE_DISPLAY_KEY;
        display_opened = 1;
        return ERROR_SUCCESS;
    }
    if (display_opened && r[0] == CE_DISPLAY_KEY) {
        if (!strcmp(name, "ord_455")) {
            display_opened = 0;
            return ERROR_SUCCESS;
        }
        if (!strcmp(name, "ord_464") && r[3] == REG_DWORD && extra[1] == 4) {
            u32 i = 0;
            while (i < value_count && !wide_equal(r[1], display_values[i].name)) i++;
            if (i == _countof(display_values)) return ERROR_NOT_ENOUGH_MEMORY;
            for (u32 j = 0; j < _countof(display_values[i].name); j++) {
                wchar_t ch = *(wchar_t *)ce_span(r[1] + j * 2u, 2);
                display_values[i].name[j] = ch;
                if (!ch) {
                    memcpy(&display_values[i].value, ce_span(extra[0], 4), 4);
                    if (i == value_count) value_count++;
                    port_log("Windows CE: DisplaySettings %ls = %u\n", display_values[i].name,
                             display_values[i].value);
                    return ERROR_SUCCESS;
                }
            }
            return ERROR_INVALID_PARAMETER;
        }
    }
    return stream_call(imp, args);
}
#endif
