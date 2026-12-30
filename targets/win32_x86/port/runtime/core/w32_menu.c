#include "w32_windows.h"
#include "w32_history.h"
#include <windows.h>

typedef struct { u32 id,flags,text,off,on; } Item;
typedef struct { u32 handle,count,help; Item items[64]; } Menu;
static Menu menus[64];
static u32 serial;
void w_state_menu(Snapshot *s) { SAVE(menus); SAVE(serial); }

static Menu *lookup(u32 h)
{
    for (u32 i=0;i<64;++i) if (menus[i].handle==h) return menus+i;
    return NULL;
}

static Menu *create(void)
{
    Menu *m=lookup(0);
    if (m) *m=(Menu){.handle=0x58000000+(++serial)};
    return m;
}

static void destroy(Menu *m)
{
    if (!m || !m->handle) return;
    m->handle=0;
    for (u32 i=0;i<m->count;++i)
        if (m->items[i].flags&MF_POPUP) destroy(lookup(m->items[i].id));
}

static u32 resource(const u32 *a,u32 type,u32 *end)
{
    u32 args[]={a[0],a[1],type};
    args[1]=w_resource(A_FindResourceA,args);
    if (!args[1]) return 0;
    u32 p=w_resource(A_LoadResource,args);
    *end=p+w_resource(A_SizeofResource,args);
    return p;
}

static u32 parse(u32 *pos,u32 end,u32 depth)
{
    if (depth>16) return 0;
    Menu *m=create();
    if (!m) return 0;
    while (m->count<64 && *pos+4<=end) {
        u32 flags=rd16(*pos); *pos+=2;
        Item *it=m->items+m->count++;
        it->flags=flags&~128u;
        if (!(flags&MF_POPUP)) { it->id=rd16(*pos); *pos+=2; }
        char text[256]; u32 n=0;
        while (*pos+2<=end && rd16(*pos) && n<255) {
            text[n++]=(char)rd16(*pos); *pos+=2;
        }
        if (*pos+2>end || rd16(*pos)) break;
        text[n]=0; it->text=w_string(text); *pos+=2;
        if (flags&MF_POPUP) {
            it->id=parse(pos,end,depth+1);
            if (!it->id) break;
        }
        if (flags&128) return m->handle;
    }
    destroy(m); return 0;
}

static u32 accelerator(WApi api,const u32 *a)
{
    if (api==A_LoadAcceleratorsA) {
        u32 end=0,p=resource(a,9,&end);
        if (!p || end-p<8 || (end-p)%8) return 0;
        return p;
    }
    u32 p=api==A_CopyAcceleratorTableA ? a[0] : a[1];
    if (!p) return 0;
    for (u32 i=0;i<4096 && w_span(p,8,0);++i,p+=8) {
        u32 flags=rd16(p),code=rd16(p+2),cmd=rd16(p+4);
        if (api==A_CopyAcceleratorTableA) {
            if (a[1]) {
                if (i>=a[2]) return i;
                u32 out=a[1]+6*i;
                wr16(out,flags&127); wr16(out+2,code); wr16(out+4,cmd);
            }
            if (flags&128) return i+1;
        } else {
            u32 msg=rd32(a[2]+4),key=rd32(a[2]+8);
            if (key==code && (msg&~4u)==(u32)(flags&1 ? WM_KEYDOWN : WM_CHAR)) {
                u32 mods=0;
                for (u32 vk=16;vk<=18;++vk) if (w_message(A_GetKeyState,&vk)) mods|=4u<<(vk-16);
                if ((flags&28)==mods) { w_send_to(a[0],WM_COMMAND,0x10000|cmd,0); return 1; }
            }
            if (flags&128) break;
        }
    }
    return 0;
}

u32 w_menu(WApi api,const u32 *a)
{
    u32 h=a[0],key=a[1],flags=a[2];
    Window *w=h ? w_lookup_window(h) : NULL;
    Menu *m=h ? lookup(h) : NULL;
    switch (api) {
    case A_LoadAcceleratorsA: case A_CopyAcceleratorTableA: case A_TranslateAcceleratorA:
        return accelerator(api,a);
    case A_IsMenu: return m!=NULL;
    case A_GetMenuContextHelpId: return m ? m->help : 0;
    case A_SetMenuContextHelpId: if (!m) return 0; m->help=key; return 1;
    case A_GetMenuDefaultItem:
        if (m) for (u32 j=0;j<m->count;++j)
            if (m->items[j].flags&MF_DEFAULT) return key ? j : m->items[j].id;
        return UINT32_MAX;
    case A_SetMenuDefaultItem: case A_CheckMenuRadioItem: {
        if (!m) return 0;
        int radio=api==A_CheckMenuRadioItem;
        u32 match=radio ? a[3] : key,mask=radio ? MF_CHECKED : MF_DEFAULT;
        for (u32 j=0;j<m->count;++j) {
            Item *it=m->items+j;
            u32 id=(radio ? (a[4]&MF_BYPOSITION) : flags) ? j : it->id;
            if (radio && (id<key || id>flags)) continue;
            it->flags=(it->flags&~mask)|(id==match ? mask : 0);
        }
        return 1;
    }
    case A_LoadMenuIndirectA: return w_error(120);
    case A_CreatePopupMenu: case A_CreateMenu: m=create(); return m ? m->handle : 0;
    case A_LoadMenuA: {
        u32 end=0,p=resource(a,4,&end);
        if (!p || end-p<4 || rd16(p)) return 0;
        p+=4+rd16(p+2);
        return parse(&p,end,0);
    }
    case A_GetMenu: return w ? w->menu : 0;
    case A_SetMenu: if (!w || (key && !lookup(key))) return 0; w->menu=key; return 1;
    case A_GetSystemMenu:
        if (!w) return 0;
        if (key) { destroy(lookup(w->system)); w->system=0; return 0; }
        if (!w->system) w->system=w_menu(A_CreateMenu,a);
        return w->system;
    case A_DrawMenuBar: return w!=NULL;
    case A_GetMenuCheckMarkDimensions: return 13|(13<<16);
    case A_DestroyMenu: destroy(m); return m!=NULL;
    case A_GetMenuItemCount: return m ? m->count : UINT32_MAX;
    case A_TrackPopupMenu: return 0; /* cancelled */
    default: break;
    }
    if (!m) return w_error(1401);
    if (api==A_GetMenuItemInfoA || api==A_SetMenuItemInfoA) flags=flags ? MF_BYPOSITION : 0;
    if (api==A_GetMenuStringA) flags=a[4];
    if (api==A_GetSubMenu || api==A_GetMenuItemID) flags=MF_BYPOSITION;
    u32 i=key;
    if (!(flags&MF_BYPOSITION))
        for (i=0;i<m->count && m->items[i].id!=key;++i) {}
    if (api==A_AppendMenuA || api==A_InsertMenuA || api==A_ModifyMenuA) {
        int append=api==A_AppendMenuA;
        if (append || key==UINT32_MAX) i=m->count;
        if (append) flags=key;
        if (api!=A_ModifyMenuA) {
            if (m->count==64 || i>m->count) return 0;
            memmove(m->items+i+1,m->items+i,(m->count-i)*sizeof(Item)); ++m->count;
        }
        if (i>=m->count) return 0;
        u32 p=a[append ? 3 : 4];
        if (p && !(flags&(MF_BITMAP|MF_OWNERDRAW|MF_SEPARATOR))) p=w_string(w_str(p));
        m->items[i]=(Item){a[append ? 2 : 3],flags,p,0,0}; return 1;
    }
    if (api==A_SetMenuItemInfoA) {
        u32 p=a[3];
        if (i>=m->count || !p || rd32(p)<44) return 0;
        Item *item=m->items+i;
        u32 mask=rd32(p+4);
        if (mask&~0x15fu) return w_error(87);
        if (mask&1) item->flags=(item->flags&~0x108bu)|(rd32(p+12)&0x108b);
        if (mask&2) item->id=rd32(p+16);
        if (mask&4) {
            u32 sub=rd32(p+20);
            if (sub) item->id=sub;
            item->flags=(item->flags&~(u32)MF_POPUP)|(sub ? MF_POPUP : 0);
        }
        if (mask&8) { item->off=rd32(p+24); item->on=rd32(p+28); }
        if (mask&0x110) item->flags=(item->flags&~0x864u)|(rd32(p+8)&0x864);
        if (mask&0x50) {
            u32 text=rd32(p+36);
            item->text=text && !(item->flags&(MF_OWNERDRAW|MF_BITMAP|MF_SEPARATOR)) ? w_string(w_str(text)) : text;
        }
        return 1;
    }
    if (api==A_GetMenuItemInfoA) {
        u32 p=a[3];
        if (i>=m->count || !p || rd32(p)<44) return 0;
        Item *item=m->items+i;
        u32 mask=rd32(p+4);
        if (mask&1) wr32(p+12,item->flags&0x108b);
        if (mask&2) wr32(p+16,item->id);
        if (mask&4) wr32(p+20,item->flags&MF_POPUP ? item->id : 0);
        if (mask&8) { wr32(p+24,item->off); wr32(p+28,item->on); }
        if (mask&0x110) wr32(p+8,item->flags&0x864);
        if (mask&0x50) {
            u32 get[]={h,i,rd32(p+36),rd32(p+40),MF_BYPOSITION};
            wr32(p+40,w_menu(A_GetMenuStringA,get));
        }
        return 1;
    }
    if (i>=m->count) return api==A_GetSubMenu || api==A_GetMenuStringA ? 0 : UINT32_MAX;
    Item *it=m->items+i;
    switch (api) {
    case A_GetMenuItemID: return it->flags&MF_POPUP ? UINT32_MAX : it->id;
    case A_GetSubMenu: return it->flags&MF_POPUP ? it->id : 0;
    case A_GetMenuState: return it->flags;
    case A_GetMenuStringA: {
        const char *str=it->text && !(it->flags&(MF_BITMAP|MF_OWNERDRAW|MF_SEPARATOR)) ? w_str(it->text) : "";
        if (!a[3] || !a[2]) return (u32)strlen(str);
        strncpy_s((char *)w_ptr(a[2],a[3],1),a[3],str,_TRUNCATE);
        return (u32)strlen(w_str(a[2]));
    }
    case A_SetMenuItemBitmaps: it->off=a[3]; it->on=a[4]; return 1;
    case A_EnableMenuItem: case A_CheckMenuItem: {
        u32 mask=api==A_EnableMenuItem ? 3 : 8,old=it->flags&mask;
        it->flags=(it->flags&~mask)|(flags&mask); return old;
    }
    case A_RemoveMenu: case A_DeleteMenu:
        if (api==A_DeleteMenu && (it->flags&MF_POPUP)) destroy(lookup(it->id));
        --m->count; memmove(it,it+1,(m->count-i)*sizeof *it); return 1;
    default: return 0;
    }
}
