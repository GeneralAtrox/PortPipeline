/* The single top-level display window in a Dreamcast CE process.
 * The class, window handle and WndProc arguments belong to the guest. */
#ifndef DC_CE_DISPLAY_H
#define DC_CE_DISPLAY_H

static u32 window_proc, window_instance;
static wchar_t class_name[64];
static int created, visible;
static u32 client_width, client_height;
static u32 quit_code;
static int quit_posted;
#define CE_WINDOW 0x101u

static u32 register_class(u32 addr)
{
    const u32 *wc = ce_span(addr, 40);
    if (window_proc || wc[1] < 0x10000u || wc[1] >= CE_SIZE + 0x10000u || !wc[9]) return 0;
    for (u32 i = 0; i < _countof(class_name); i++) {
        memcpy(class_name + i, ce_span(wc[9] + i * 2, 2), 2);
        if (!class_name[i]) {
            window_proc = wc[1] | GUEST_RAM_BASE;
            window_instance = wc[4];
            port_log("Windows CE: registered class, procedure %08x\n", window_proc);
            return 1;
        }
    }
    return 0;
}

static u32 send_message(u32 msg, u32 wp, u32 lp)
{
    PortTcArgs args = {0};
    args.r[0] = CE_WINDOW;
    args.r[1] = msg;
    args.r[2] = wp;
    args.r[3] = lp;
    return tc_call(window_proc, &args);
}

static u32 create_window(const PortTcArgs *args)
{
    const u32 *r = args->r;
    /* CE SH-4 reserves four home slots before the remaining arguments. */
    const u32 *s = args->s + 4;
    if (!window_proc || created || !r[1] || memcmp(class_name, ce_span(r[1],
            (u32)(wcslen(class_name) + 1) * 2u), (wcslen(class_name) + 1) * 2)) return 0;
    u32 sp = port_tx_enter(0, 48);
    u32 width = s[2] == (u32)CW_USEDEFAULT ? 640u : s[2];
    u32 height = s[3] == (u32)CW_USEDEFAULT ? 480u : s[3];
    const u32 cs[] = {0, window_instance, 0, 0, height, width, s[1], s[0], r[3], r[2], r[1], r[0]};
    memcpy(ce_span(sp, sizeof cs), cs, sizeof cs);
    u32 ret = send_message(WM_CREATE, 0, sp);
    port_tx_leave(sp, 48);
    if (ret == UINT32_MAX) return 0;
    created = 1;
    client_width = width;
    client_height = height;
    port_log("Windows CE: window %ux%u\n", width, height);
    if (r[3] & WS_VISIBLE) {
        visible = 1;
        send_message(WM_NCACTIVATE, TRUE, 0);
        send_message(WM_ACTIVATE, WA_ACTIVE, 0);
        send_message(WM_SETFOCUS, 0, 0);
    }
    return CE_WINDOW;
}

static u32 show_window(u32 window, u32 command)
{
    if (!created || window != CE_WINDOW) return FALSE;
    int old = visible;
    visible = command != SW_HIDE;
    if (!old && visible) {
        send_message(WM_NCACTIVATE, TRUE, 0);
        send_message(WM_ACTIVATE, WA_ACTIVE, 0);
        send_message(WM_SETFOCUS, 0, 0);
    } else if (old && !visible) {
        send_message(WM_KILLFOCUS, 0, 0);
        send_message(WM_ACTIVATE, WA_INACTIVE, 0);
        send_message(WM_NCACTIVATE, FALSE, 0);
    }
    return (u32)old;
}

static u32 window_rect(u32 window, u32 rect)
{
    if (!created || window != CE_WINDOW || !rect) return FALSE;
    u32 bounds[] = {0, 0, client_width, client_height};
    memcpy(ce_span(rect, sizeof bounds), bounds, sizeof bounds);
    return TRUE;
}

/* Activation and focus are delivered synchronously by show_window.
 * The host handles its own message pump, and the game polls the pad
 * with DirectInput. Only the guest's posted quit belongs in this queue. */
static u32 message_call(const CeImport *imp, const PortTcArgs *args)
{
    const u32 *r = args->r;
    if (!strcmp(imp->name, "ord_866")) {
        quit_posted = 1;
        quit_code = r[0];
        return 0;
    }
    int peek = !strcmp(imp->name, "ord_864");
    if (!quit_posted) return peek ? 0 : unsupported(imp, args);
    u32 message[7] = {0, WM_QUIT, quit_code, 0, (u32)dc_game_ticks(1000), 0, 0};
    memcpy(ce_span(r[0], sizeof message), message, sizeof message);
    if (!peek || (args->s[4] & PM_REMOVE)) quit_posted = 0;
    return (u32)peek;
}

static u32 default_proc(const CeImport *imp, const PortTcArgs *args)
{
    if (args->r[0] != CE_WINDOW) return unsupported(imp, args);
    switch (args->r[1]) {
    case WM_CREATE:
    case WM_ACTIVATE:
    case WM_SETFOCUS:
    case WM_KILLFOCUS: return 0;
    case WM_NCACTIVATE: return 1;
    default: return unsupported(imp, args);
    }
}
#endif
