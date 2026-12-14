/* Custom values for the base's console submenus. Follow host_online.cpp's
 * owner-modal edit dialog, which is private to the network menu. */
#include <windows.h>
#include <string.h>
#include "sat_display.h"
#include "host.h"

typedef struct Prompt { int kind; char *value; } Prompt;
enum { LABEL = 100, EDITBOX = 101 };

static INT_PTR CALLBACK dialog(HWND d, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_INITDIALOG) {
        Prompt *p = (Prompt *)lp;
        SetWindowLongPtrW(d, DWLP_USER, lp);
        SetWindowTextW(d, p->kind == 1 ? L"Aspect ratio" : p->kind ? L"Output resolution" : L"Internal resolution");
        SetDlgItemTextW(d, LABEL, p->kind == 1 ? L"Width:height (for example 2.39:1) or auto" :
                                            L"Width x height (for example 1920x1080, up to 16384 per side)");
        SendDlgItemMessageW(d, EDITBOX, EM_SETLIMITTEXT, 63, 0);
        SetDlgItemTextA(d, EDITBOX, p->value);
        SendDlgItemMessageW(d, EDITBOX, EM_SETSEL, 0, -1);
        SetFocus(GetDlgItem(d, EDITBOX));
        return FALSE;
    }
    if (msg != WM_COMMAND || (LOWORD(wp) != IDOK && LOWORD(wp) != IDCANCEL)) return FALSE;
    if (LOWORD(wp) == IDOK) {
        Prompt *p = (Prompt *)GetWindowLongPtrW(d, DWLP_USER);
        GetDlgItemTextA(d, EDITBOX, p->value, 64);
        if (!sat_display_valid(p->kind, p->value)) {
            SetDlgItemTextW(d, LABEL, p->kind == 1 ? L"Invalid ratio. Try 16:9, 2.39:1 or auto." :
                                                L"Use 64x48 to 16384x16384, e.g. 1920x1080.");
            SetFocus(GetDlgItem(d, EDITBOX));
            return TRUE;
        }
    }
    EndDialog(d, LOWORD(wp));
    return TRUE;
}

static WORD *control(WORD *at, DWORD style, short x, short y, short w, short h, WORD id, WORD cls, const wchar_t *label)
{
    DLGITEMTEMPLATE item = {WS_CHILD | WS_VISIBLE | style, 0, x, y, w, h, id};
    if ((UINT_PTR)at & 2u) *at++ = 0;
    memcpy(at, &item, sizeof item);
    at += sizeof item / sizeof *at;
    *at++ = 0xffff;
    *at++ = cls;
    while (*label) *at++ = *label++;
    *at++ = 0;
    *at++ = 0;
    return at;
}

int sat_display_prompt(int kind, char value[64])
{
    HWND owner = (HWND)host_window_hwnd();
    if (!owner) return 0;
    Prompt prompt = {kind, value};
    DLGTEMPLATE head = {DS_MODALFRAME | DS_CENTER | WS_POPUP | WS_CAPTION | WS_SYSMENU, 0, 4, 0, 0, 246, 76};
    DWORD data[128] = {0};
    memcpy(data, &head, sizeof head);
    WORD *at = (WORD *)data + sizeof head / sizeof(WORD) + 3;
    at = control(at, 0, 7, 7, 232, 26, LABEL, 0x82, L"");
    at = control(at, WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 7, 35, 232, 14, EDITBOX, 0x81, L"");
    at = control(at, BS_DEFPUSHBUTTON | WS_TABSTOP, 135, 56, 50, 14, IDOK, 0x80, L"OK");
    control(at, WS_TABSTOP, 189, 56, 50, 14, IDCANCEL, 0x80, L"Cancel");
    return DialogBoxIndirectParamW(GetModuleHandleW(NULL), (DLGTEMPLATE *)data, owner, dialog, (LPARAM)&prompt) == IDOK;
}
