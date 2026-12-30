/* Cold library requests use the guest ABI even when a service is absent.
 * Never pass a guest pointer, callback, HWND or COM interface to the shell. */
#include <windows.h>
#include "w32_loader.h"

static void trace_text(const char *label,u32 p,int wide)
{
    fprintf(stderr," %s=\"",label);
    if (p && p<65536) fprintf(stderr,"#%u",p);
    else if (p && !wide) fputs(w_str(p),stderr);
    else if (p) {
        const wchar_t *s=w_utf16(p);
        int n=WideCharToMultiByte(CP_UTF8,0,s,-1,NULL,0,NULL,NULL);
        char *utf8=n ? malloc((size_t)n) : NULL;
        if (utf8 && WideCharToMultiByte(CP_UTF8,0,s,-1,utf8,n,NULL,NULL)) fputs(utf8,stderr);
        free(utf8);
    }
    fputc('"',stderr);
}

static u32 message_box(WApi api,const u32 *a)
{
    int wide=api==A_MessageBoxW || api==A_MessageBoxExW;
    /* Acknowledge notifications. Never synthesize acceptance, retry or consent. */
    static const u32 buttons[]={IDOK,IDCANCEL,IDABORT,IDCANCEL,IDNO,IDCANCEL,IDCANCEL};
    u32 kind=a[3]&15,button=kind<7 ? buttons[kind] : IDCANCEL;
    fprintf(stderr,"MessageBox%c",wide ? 'W' : 'A');
    trace_text("caption",a[2],wide); trace_text("text",a[1],wide);
    fprintf(stderr," result=%u\n",button);
    return button;
}

static u32 denied(WApi api,const u32 *a)
{
    int wide=api==A_CreateProcessW || api==A_ShellExecuteW;
    int shell=api==A_ShellExecuteA || api==A_ShellExecuteW;
    fprintf(stderr,"%s%c denied",shell ? "ShellExecute" : "CreateProcess",wide ? 'W' : 'A');
    trace_text("file",a[shell ? 2 : 0],wide);
    trace_text("args",a[shell ? 3 : 1],wide);
    fputc('\n',stderr);
    if (!shell) return w_error(ERROR_FILE_NOT_FOUND);
    w_error(ERROR_ACCESS_DENIED);
    return ERROR_ACCESS_DENIED;
}

/* Both dialog ABIs use UTF-16 templates. Fields can also be resource IDs. */
static u32 field(u32 p,u32 end,char *title,const char *label)
{
    if (!p || p>=end || end-p<2 || !w_span(p,2,0)) return 0;
    if (rd16(p)==65535) {
        if (end-p<4 || !w_span(p,4,0)) return 0;
        if (label) fprintf(stderr," %s=\"#%u\"",label,rd16(p+2));
        return p+4;
    }
    for (u32 i=0;i<(end-p)/2 && i<32768;++i) {
        if (!w_span(p+2*i,2,0)) return 0;
        u32 ch=rd16(p+2*i);
        if (title && i<259) title[i]=ch>255 ? '?' : (char)ch;
        if (!ch) {
            if (label) trace_text(label,p,1);
            return p+2*i+2;
        }
    }
    return 0;
}

u32 w_dialog_window(u32 parent,u32 id,u32 proc,u32 style,const char *title,u32 coords);

static u32 dialog(WApi api,const u32 *a)
{
    int modal=api==A_DialogBoxParamA || api==A_DialogBoxParamW ||
              api==A_DialogBoxIndirectParamA || api==A_DialogBoxIndirectParamW;
    int named=api==A_CreateDialogParamA || api==A_CreateDialogParamW ||
              api==A_DialogBoxParamA || api==A_DialogBoxParamW;
    int wide=api==A_DialogBoxParamW || api==A_CreateDialogParamW ||
             api==A_DialogBoxIndirectParamW || api==A_CreateDialogIndirectParamW;
    u32 p=a[1],end=0x70000000,hwnd=0;
    fprintf(stderr,"%s%sParam%c",modal ? "DialogBox" : "CreateDialog",named ? "" : "Indirect",wide ? 'W' : 'A');
    if (named) {
        u32 args[]={a[0],p,5};
        trace_text("template",p,wide);
        args[1]=w_resource(wide ? A_FindResourceW : A_FindResourceA,args);
        if (!args[1]) goto invalid;
        p=w_resource(A_LoadResource,args);
        end=p+w_resource(A_SizeofResource,args);
    }
    if (!p || !w_span(p,4,0)) goto invalid;
    int ex=rd32(p)==0xffff0001;
    u32 coords=p+(ex ? 18 : 10);
    if (coords+8>end || !w_span(p,coords+8-p,0)) goto invalid;
    u32 style=rd32(p+(ex ? 12 : 0)),n=rd16(p+(ex ? 16 : 8));
    char title[260]={0};
    p=field(coords+8,end,NULL,NULL);
    p=field(p,end,NULL,NULL);
    p=field(p,end,title,"caption");
    if (p && (style&64)) p=field(p+(ex ? 6 : 2),end,NULL,NULL);
    if (!p) goto invalid;
    if (!modal) {
        if (n>31 || !a[3]) goto invalid;
        hwnd=w_dialog_window(a[2],0,a[3],style,title,coords);
        if (!hwnd) goto invalid;
    }
    for (u32 i=0;i<n;++i) {
        p=(p+3)&~3u;
        u32 bytes=ex ? 24 : 18;
        if (p+bytes>end || !w_span(p,bytes,0)) goto invalid;
        u32 id=ex ? rd32(p+20) : rd16(p+16);
        u32 flags=rd32(p+(ex ? 8 : 0));
        coords=p+(ex ? 12 : 8);
        title[0]=0;
        p=field(p+bytes,end,NULL,NULL);
        p=field(p,end,title,"text");
        if (!p || p+2>end || !w_span(p,2,0)) goto invalid;
        if (hwnd && !w_dialog_window(hwnd,id,0,flags,title,coords)) goto invalid;
        u32 extra=rd16(p);
        p+=ex ? 2+extra : extra ? extra : 2;
        if (p>end) goto invalid;
    }
    if (modal) {
        fputs(" cancelled\n",stderr);
        return IDCANCEL;
    }
    fputs(" modeless\n",stderr);
    w_send_to(hwnd,0x110,0,a[4]);
    return hwnd;
invalid:
    fputs(" unavailable\n",stderr);
    if (hwnd) w_user(A_DestroyWindow,&hwnd);
    w_error(ERROR_INVALID_DATA);
    return modal ? UINT32_MAX : 0;
}

u32 w_mfc(WApi api,const u32 *a)
{
    u32 p=a[0],q=a[1];
    switch (api) {
    case A_DialogBoxParamA: case A_DialogBoxParamW:
    case A_DialogBoxIndirectParamA: case A_DialogBoxIndirectParamW:
    case A_CreateDialogParamA: case A_CreateDialogParamW:
    case A_CreateDialogIndirectParamA: case A_CreateDialogIndirectParamW: return dialog(api,a);
    case A_MessageBoxExA: case A_MessageBoxExW: case A_MessageBoxA: case A_MessageBoxW: return message_box(api,a);
    case A_CreateProcessA: case A_CreateProcessW: case A_ShellExecuteA: case A_ShellExecuteW: return denied(api,a);
    case A_PropertySheetA: case A_PropertySheetW:
        if (!w_span(p,24,0) || rd32(p)<24) { w_error(87); return UINT32_MAX; }
        fprintf(stderr,"PropertySheet%c",api==A_PropertySheetW ? 'W' : 'A');
        trace_text("caption",rd32(p+20),api==A_PropertySheetW);
        fputs(" cancelled\n",stderr);
        return 0;
    case A_RegCreateKeyA: {
        u32 args[]={p,q,0,0,0,0x2001f,0,a[2],0};
        return w_registry(A_RegCreateKeyExA,args);
    }
    case A_RegQueryValueA: case A_RegSetValueA: {
        u32 tmp=w_thread->cpu.esp-16,key=p;
        if (q && *w_str(q)) {
            u32 args[]={p,q,tmp};
            u32 result=api==A_RegSetValueA ? w_mfc(A_RegCreateKeyA,args) : w_registry(A_RegOpenKeyA,args);
            if (result) return result;
            key=rd32(tmp);
        }
        u32 get[]={key,0,0,0,a[2],a[3]},put[]={key,0,0,a[2],a[3],a[4]};
        u32 result=api==A_RegSetValueA ? w_registry(A_RegSetValueExA,put) : w_registry(A_RegQueryValueExA,get);
        if (key!=p) w_registry(A_RegCloseKey,&key);
        return result;
    }
    case A_RegDeleteKeyA: case A_RegEnumKeyA: case A_RegDeleteValueA: return w_registry(api,a);
    case A_OleInitialize: return w_ole(A_CoInitialize,a);
    case A_OleUninitialize: return w_ole(A_CoUninitialize,a);
    case A_SysAllocStringLen: {
        if (q>0x7fffff8) return 0;
        u32 args[]={p,q*2}; return w_extended(A_SysAllocStringByteLen,args);
    }
    case A_SysReAllocStringLen: {
        u32 value=w_mfc(A_SysAllocStringLen,a+1),old=rd32(p);
        if (!value) return 0;
        w_extended(A_SysFreeString,&old); wr32(p,value); return 1;
    }
    case A_VariantCopy:
        if (p!=q) {
            u32 type=rd16(q),value=0;
            if (type==8) {
                u32 src=rd32(q+8);
                if (src) {
                    u32 args[]={src,rd32(src-4)};
                    value=w_extended(A_SysAllocStringByteLen,args);
                    if (!value) return 0x8007000eu;
                }
            } else if (type==9 || type==13 || type>=0x2000) return 0x80004001u;
            w_extended(A_VariantClear,&p);
            memmove(w_ptr(p,16,1),w_ptr(q,16,0),16);
            if (type==8) wr32(p+8,value);
        }
        return 0;
    case A_GetFileTitleA: {
        const char *title=w_basename(w_str(p));
        u32 n=(u32)strlen(title)+1;
        if (n>a[2]) return n;
        memcpy(w_ptr(q,n,1),title,n); return 0;
    }
    case A_InitCommonControls: case A_CommDlgExtendedError: return 0;
    case A_ImageList_Add: case A_ImageList_AddMasked: case A_ImageList_ReplaceIcon:
    case A_ImageList_GetBkColor: case A_ImageList_SetBkColor: case A_LBItemFromPt:
    case A_DocumentPropertiesA: return UINT32_MAX;
    case A_OleIsRunning: case A_IsAccelerator: case A_OleCreateMenuDescriptor:
    case A_OleDuplicateData: case A_OleGetIconOfClass: case A_DosDateTimeToVariantTime: return 0;
    default:
        if (api>=A_CLSIDFromProgID && api<=A_VariantCopy) return 0x80004001u;
        if (api>A_OleUIAddVerbMenuA && api<=A_OleUIUpdateLinksA) return 2;
        return w_error(120);
    }
}
