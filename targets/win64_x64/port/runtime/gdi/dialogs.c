/* Headless USER resources. All references are guest addresses or indices. */
#include "extensions.h"
#include "resource_tree.h"
#include <windows.h>
enum { IMAGE_KIND=1, ACCEL_KIND, MENU_KIND };
typedef struct Resource {u64 handle,owner,data;u32 kind,bytes,type,shared;} Resource;
typedef struct Control {u64 window,text;u32 id,check;} Control;
typedef struct Dialog {u64 hwnd,result;u32 done,modal;} Dialog;
typedef struct MenuRow {u64 owner,submenu,text;u32 id,state;} MenuRow;
typedef struct UiState {
    u32 serial;
    Resource objects[128];
    Control items[128];
    Dialog dialogs[16];
    MenuRow menu[64];
    u64 caret;
    s32 caret_x,caret_y;
} UiState;

static u64 resource(Machine *m,u64 module,u32 type,u64 id,u32 *bytes)
{
    const WModule *p=w_image(m,module?module:m->base);
    if(!p || (module && module!=m->base+p->offset)) return 0;
    u64 base=m->base+p->offset,entry=w_resource_entry(m,base,p->length,type,id);
    if(!entry) return 0;
    u64 rva=GET(entry,4),n=GET(entry+4,4);
    if(!n || n+rva>p->length) return 0;
    *bytes=(u32)n;return base+rva;
}
static u64 load_string(Machine *m)
{
    u32 id=U(1),size=0;
    u64 p=resource(m,A(0),6,(id>>4)+1,&size),out=A(2);
    if(!p || !out) return 0;
    for(u32 i=0;i<=(id&15);i++){
        if(size<2) return 0;
        u32 n=(u32)GET(p,2);
        if(2+2*n>size) return 0;
        if(i==(id&15)){
            if(!U(3)){PUT(out,8,p+2);return n;}
            if(n>=U(3)) n=U(3)-1;
            if(n) memcpy(M(out,2*n),R(p+2,2*n),2*n);
            PUT(out+2*n,2,0);return n;
        }
        size-=2+n*2;p+=2+n*2;
    }
    return 0;
}
static Resource *find_object(UiState *s,u64 h,u32 kind)
{
    for(int i=0;i<128;i++){
        Resource *r=s->objects+i;
        if(h && r->handle==h && r->kind==kind) return r;
    }
    return NULL;
}
static void release(Machine *m,UiState *s,Resource *r)
{
    if(r->kind==MENU_KIND) for(int j=0;j<64;j++) if(s->menu[j].owner==r->handle){
        w_free(m,s->menu[j].text);memset(s->menu+j,0,sizeof(MenuRow));
    }
    memset(r,0,sizeof *r);
}
static u64 acquire(UiState *s,u32 kind,u64 owner,u64 data,u32 len,u32 type,u32 shared)
{
    Resource *slot=NULL;
    for(int i=0;i<128;i++){
        Resource *r=s->objects+i;
        if(shared && r->shared && r->kind==kind && r->owner==owner && r->data==data &&
           r->type==type) return r->handle;
        if(!slot && !r->handle) slot=r;
    }
    if(!slot) return 0;
    slot->kind=kind;slot->owner=owner;slot->data=data;slot->bytes=len;
    slot->shared=shared;slot->type=type;
    return slot->handle=0x66000000+(++s->serial&0xffffff);
}
static u64 control(Machine *m,UiState *s,const char *name)
{
    u64 h=A(0),arg=A(2),param=A(3);
    if(!h) return 0;
    Control *item=NULL;
    for(int i=0;i<128;i++){
        Control *p=s->items+i;
        if(p->window==h && p->id==U(1)){item=p;break;}
        if(!p->window && !item) item=p;
    }
    if(!item) return failed(m,8);
    item->window=h;item->id=U(1);
    if(IS("GetDlgItem")) return 0x67000000ull+(u64)(item-s->items);
    int send=IS("SendDlgItemMessageW");
    u32 msg=send?U(2):IS("CheckDlgButton")?BM_SETCHECK:
        IS("IsDlgButtonChecked")?BM_GETCHECK:IS("GetDlgItemTextW")?WM_GETTEXT:WM_SETTEXT;
    u64 value=send || msg==WM_GETTEXT?param:arg,text=send?A(4):arg;
    if(msg==BM_SETCHECK){item->check=(u32)value;return IS("CheckDlgButton");}
    if(msg==BM_GETCHECK) return item->check;
    if(msg==WM_SETTEXT){
        u64 p=0;
        if(text && IS("SetDlgItemTextA")){
            int n=MultiByteToWideChar(1252,0,STR(text),-1,NULL,0);
            if(n<=0) return 0;
            p=w_alloc(m,2ull*(u32)n);
            if(p) MultiByteToWideChar(1252,0,STR(text),-1,(wchar_t *)M(p,2ull*(u32)n),n);
        }else if(text) p=w_copy(m,w_wide(m,text),2*(wcslen(w_wide(m,text))+1));
        if(text && !p) return failed(m,8);
        w_free(m,item->text);item->text=p;return 1;
    }
    const wchar_t *src=item->text?w_wide(m,item->text):L"";
    u64 n=wcslen(src);
    if(msg==WM_GETTEXTLENGTH) return n;
    if(msg!=WM_GETTEXT || !text || !value) return 0;
    if(n>=value) n=value-1;
    memcpy(M(text,n*2+2),src,n*2);PUT(text+n*2,2,0);return n;
}
static void forget(Machine *m,UiState *s,u64 hwnd)
{
    for(int j=0;j<128;j++){
        Control *p=s->items+j;
        if(p->window==hwnd){w_free(m,p->text);memset(p,0,sizeof *p);}
        Resource *r=s->objects+j;
        if(r->kind==MENU_KIND && r->owner==hwnd) release(m,s,r);
    }
}
static u64 dialog(Machine *m,UiState *s,const char *name)
{
    u64 a=A(0),b=A(1),proc=A(3);
    if(IS("EndDialog") || IS("DestroyWindow")){
        if(!a) return 0;
        for(int j=0;j<16;j++) if(s->dialogs[j].hwnd==a){
            Dialog *d=s->dialogs+j;
            if(d->modal){d->result=b;d->done=1;return 1;}
            memset(d,0,sizeof *d);break;
        }
        forget(m,s,a);return w_windows(m,"DestroyWindow");
    }
    int modal=!strncmp(name,"DialogBox",9);
    u32 bytes;
    if(!b || (!strstr(name,"Indirect") && !resource(m,a,5,b,&bytes))){
        failed(m,ERROR_RESOURCE_NAME_NOT_FOUND);return modal?BAD64:0;
    }
    for(u32 i=0;i<16;i++){
        GuestWindow *w=m->d.windows+i;
        Dialog *d=s->dialogs+i;
        if(w->hwnd || d->hwnd) continue;
        u64 h=0x57000001+i;
        d->hwnd=h;d->modal=(u32)modal;d->result=IDCANCEL;
        w->hwnd=h;w->proc=proc;w->width=320;w->height=200;w->style=WS_VISIBLE;
        if(proc) w_call(m,proc,h,WM_INITDIALOG,0,A(4));
        if(!modal) return d->hwnd;
        if(!d->done && proc) w_call(m,proc,h,WM_COMMAND,IDCANCEL,0);
        u64 result=d->result;
        if(proc) w_call(m,proc,h,WM_DESTROY,0,0);
        forget(m,s,h);w_free(m,w->title);
        memset(w,0,sizeof *w);memset(d,0,sizeof *d);return result;
    }
    failed(m,8);return modal?BAD64:0;
}
static u64 menu(Machine *m,UiState *s,const char *name)
{
    u64 h=A(0),p=A(3);
    if(IS("CreatePopupMenu")) return acquire(s,MENU_KIND,0,0,0,0,0);
    if(IS("GetSystemMenu")){
        if(!h) return 0;
        if(!U(1)) return acquire(s,MENU_KIND,h,0,0,0,1);
        for(int j=0;j<128;j++) if(s->objects[j].owner==h && s->objects[j].kind==MENU_KIND)
            release(m,s,s->objects+j);
        return 0;
    }
    if(IS("GetMenuItemRect")) h=A(1);
    Resource *r=find_object(s,h,MENU_KIND);
    if(IS("GetMenuItemCount")){
        if(!r){failed(m,ERROR_INVALID_MENU_HANDLE);return (u32)-1;}
        u32 count=0;
        for(int i=0;i<64;i++) count+=s->menu[i].owner==h;
        return count;
    }
    if(!r) return failed(m,6);
    if(IS("GetMenuItemRect") || IS("TrackPopupMenuEx"))
        return failed(m,ERROR_NOT_SUPPORTED); /* No visible menu. */
    if(IS("SetMenuInfo")){
        if(!w_try_ptr(m,A(1),sizeof(MENUINFO),0) || GET(A(1),4)!=sizeof(MENUINFO)) return failed(m,87);
        if(GET(A(1)+4,4)&~(u32)MIM_MENUDATA) return failed(m,ERROR_NOT_SUPPORTED);
        if(GET(A(1)+4,4)&MIM_MENUDATA) r->data=GET(A(1)+offsetof(MENUINFO,dwMenuData),8);
        return 1;
    }
    if(IS("RemoveMenu")){
        u32 index=0;
        for(int j=0;j<64;j++){
            MenuRow *row=s->menu+j;
            if(row->owner!=h || ((U(2)&MF_BYPOSITION)?index++:row->id)!=U(1)) continue;
            w_free(m,row->text);
            memmove(row,row+1,(63ull-j)*sizeof *row);
            memset(s->menu+63,0,sizeof *row);return 1;
        }
        return failed(m,ERROR_MENU_ITEM_NOT_FOUND);
    }
    if(IS("DestroyMenu")){release(m,s,r);return 1;}
    if(!p || GET(p,4)<72) return failed(m,87);
    u32 mask=(u32)GET(p+4,4),index=0;
    for(int j=0;j<64;j++){
        MenuRow *row=s->menu+j;
        if(IS("InsertMenuItemW")){
            if(row->owner) continue;
            row->owner=h;row->id=(u32)GET(p+16,4);row->state=(u32)GET(p+12,4);
            if(mask&MIIM_SUBMENU) row->submenu=GET(p+24,8);
            if(mask&(MIIM_STRING|MIIM_TYPE)){
                u64 src=GET(p+56,8);
                if(src) row->text=w_copy(m,w_wide(m,src),2*(wcslen(w_wide(m,src))+1));
            }
            return 1;
        }
        if(row->owner!=h || U(1)!=(U(2)?index++:row->id)) continue;
        if(mask&MIIM_ID) PUT(p+16,4,row->id);
        if(mask&MIIM_STATE) PUT(p+12,4,row->state);
        if(mask&MIIM_SUBMENU) PUT(p+24,8,row->submenu);
        if(mask&(MIIM_STRING|MIIM_TYPE)){
            u64 text=GET(p+56,8),cap=GET(p+64,4);
            const wchar_t *src=row->text?w_wide(m,row->text):L"";
            size_t n=wcslen(src);
            if(text && cap){
                if(n>=cap) n=cap-1;
                memcpy(M(text,n*2+2),src,n*2);PUT(text+n*2,2,0);
            }
            PUT(p+64,4,n);
        }
        return 1;
    }
    return 0;
}
static u64 from_file(Machine *m,UiState *s,u64 src,u32 type)
{
    wchar_t path[260];
    if(!src || !w_path(m,src,0,path)) return failed(m,ERROR_INVALID_NAME);
    FILE *file=_wfopen(path,L"rb");
    if(!file) return failed(m,ERROR_FILE_NOT_FOUND);
    u16 header[3];
    int ok=fread(header,1,sizeof header,file)==sizeof header;
    fclose(file);
    if(!ok || (!type?header[0]!=0x4d42:header[0] || header[1]!=type || !header[2]))
        return failed(m,ERROR_BAD_FORMAT);
    return acquire(s,IMAGE_KIND,0,0,0,type,0);
}
static u64 accelerate(Machine *m,UiState *s,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("LoadAcceleratorsW")){
        u32 bytes=0;
        u64 data=resource(m,a,9,b,&bytes);
        return data?acquire(s,ACCEL_KIND,a,data,bytes,0,0):0;
    }
    Resource *r=find_object(s,IS("DestroyAcceleratorTable")?a:b,ACCEL_KIND);
    if(!r) return failed(m,6);
    if(IS("DestroyAcceleratorTable")){release(m,s,r);return 1;}
    if(!c) return 0;
    for(u32 i=0;i+8<=r->bytes;i+=8){
        u64 row=r->data+i,flags=GET(row,2);
        u8 *keys=m->d.keys;
        if(GET(c+8,4)==((flags&1)?WM_KEYDOWN:WM_CHAR) && GET(c+16,8)==GET(row+2,2) &&
           !!(flags&4)==!!(keys[VK_SHIFT]&128) && !!(flags&8)==!!(keys[VK_CONTROL]&128) &&
           !!(flags&16)==!!(keys[VK_MENU]&128)){
            u64 fn=w_proc(&m->d,a);
            if(fn) w_call(m,fn,a,WM_COMMAND,0x10000+GET(row+4,2),0);
            return 1;
        }
        if(flags&128) break;
    }
    return 0;
}
u64 w_dialogs(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),d=A(3);
    if(IS("DWriteCreateFactory") || IS("UiaGetReservedNotSupportedValue")){
        u64 out=IS("DWriteCreateFactory")?c:a;
        if(!w_try_ptr(m,out,8,1)) return 0x80004003u;
        PUT(out,8,0);return 0x80004001u;
    }
    if(IS("UiaLookupId")) return 0;
    if(IS("SetWindowsHookExA")) return failed(m,ERROR_NOT_SUPPORTED);
    if(IS("MessageBeep")) return 1;
    if(IS("ToUnicodeEx")){
        if(!w_try_ptr(m,c,256,0) || (s32)A(4)<=0 || !w_try_ptr(m,d,2,1)) return 0;
        const u8 *keys=R(c,256);
        if(keys[VK_CONTROL]&128 || keys[VK_MENU]&128) return 0;
        int shift=!!(keys[VK_SHIFT]&128);
        u32 k=U(0);
        if(k>='A' && k<='Z') k+=(shift^(keys[VK_CAPITAL]&1))?0:32;
        else if(k>='0' && k<='9'){if(shift) k=(u8)")!@#$%^&*("[k-'0'];}
        else if(k!=VK_SPACE && k!=VK_RETURN && k!=VK_TAB && k!=VK_BACK) return 0;
        PUT(d,2,k);return 1;
    }
    if(!strncmp(name,"Uia",3)){
        if(IS("UiaHostProviderFromHwnd")){if(!b) return 0x80004003;PUT(b,8,0);return 1;}
        return 0; /* No clients or host automation providers. */
    }
    if(IS("SetWindowTheme")) return a?0:0x80070006;
    if(IS("GetCaretBlinkTime")) return 530;
    if(IS("GetDialogBaseUnits")) return 0x00100008;
    if(IS("GetDCEx")){
        for(u32 i=0;i<16;i++) if(a && m->d.windows[i].hwnd==a) return i+1;
        return 1;
    }
    if(IS("GetSysColor")) return a==COLOR_WINDOW?0xffffff:a==COLOR_BTNFACE?0xf0f0f0:0;
    if(IS("GetSysColorBrush")) return a<31?a+1:0;
    if(IS("CopyRect")){if(!a || !b) return 0;memmove(M(a,16),R(b,16),16);return 1;}
    if(IS("OffsetRect")){
        if(!a) return 0;
        for(u32 i=0;i<4;i++) PUT(a+i*4,4,GET(a+i*4,4)+((i&1)?c:b));
        return 1;
    }
    if(IS("LoadStringW")) return load_string(m);
    if(IS("PrintWindow")) return failed(m,ERROR_NOT_SUPPORTED);
    if(IS("AddClipboardFormatListener")) return a?1:failed(m,ERROR_INVALID_WINDOW_HANDLE);
    UiState *s=extension(m,X_DIALOG,sizeof *s);
    if(!s) return failed(m,8);
    if(IS("CreateCaret") || strstr(name,"ForPerMonitorDPI")){
        int found=a && a==m->d.window;
        for(int i=0;i<16;i++) if(a && a==m->d.windows[i].hwnd) found=1;
        if(!found) return failed(m,ERROR_INVALID_WINDOW_HANDLE);
        if(!IS("CreateCaret")) return w_try_ptr(m,b,8,1)?1:failed(m,87); /* 96 DPI */
        if(b>1) return failed(m,ERROR_NOT_SUPPORTED);
        s->caret=a;s->caret_x=s->caret_y=0;return 1;
    }
    if(IS("SetCaretPos") || IS("DestroyCaret")){
        if(!s->caret) return failed(m,6);
        if(IS("DestroyCaret")) s->caret=0;
        else{s->caret_x=(s32)a;s->caret_y=(s32)b;}
        return 1;
    }
    if(IS("LoadCursorFromFileW")) return from_file(m,s,a,IMAGE_CURSOR);
    if(IS("DrawStateW")){
        u32 op=U(9)&15;
        if(!a || !d) return 0;
        if(op==DST_ICON || op==DST_BITMAP) return find_object(s,d,IMAGE_KIND)!=NULL;
        return op==DST_TEXT || op==DST_PREFIXTEXT;
    }
    if(strstr(name,"Dlg")) return control(m,s,name);
    if(IS("IsDialogMessageW")) return 0;
    if(strstr(name,"Dialog") || IS("DestroyWindow")) return dialog(m,s,name);
    if(strstr(name,"Menu")) return menu(m,s,name);
    if(strstr(name,"Accelerator")) return accelerate(m,s,name);
    if(IS("CreateIcon")){
        /* Resource handles are guest-only. DrawIconEx checks the image type. */
        if(!U(1) || !U(2) || U(1)>16384 || U(2)>16384 || (u8)d!=1 ||
           !(u8)A(4) || (u8)A(4)>32) return failed(m,87);
        u64 mask=((U(1)+15)/16)*2ull*U(2);
        u64 color=((U(1)*(u8)A(4)+15)/16)*2ull*U(2);
        if(!w_try_ptr(m,A(5),mask,0) || !w_try_ptr(m,A(6),color,0)) return failed(m,87);
        return acquire(s,IMAGE_KIND,a,0,0,IMAGE_ICON,0);
    }
    if(IS("LoadImageW")){
        u32 type=U(2),flags=U(5),bytes=0;
        if(type>2 || !b) return failed(m,87);
        if(flags&LR_LOADFROMFILE) return from_file(m,s,b,type);
        u64 data=!a && b<=65535?b:resource(m,a,!type?2:type==1?14:12,b,&bytes);
        if(!data) return failed(m,ERROR_RESOURCE_NAME_NOT_FOUND);
        return acquire(s,IMAGE_KIND,a,data,bytes,type,flags&LR_SHARED);
    }
    Resource *r=find_object(s,IS("DrawIconEx")?d:a,IMAGE_KIND);
    if(!r) return failed(m,6);
    if(IS("CopyImage")){
        if(U(1)!=r->type) return failed(m,87);
        u64 copy=acquire(s,IMAGE_KIND,r->owner,r->data,r->bytes,r->type,0);
        if(copy && (U(4)&LR_COPYDELETEORG) && !r->shared) release(m,s,r);
        return copy;
    }
    if(IS("DrawIconEx")) return a && r->type!=IMAGE_BITMAP;
    if(!r->shared) release(m,s,r);
    return 1;
}
