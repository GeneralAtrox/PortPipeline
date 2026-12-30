/* A single virtual monitor. Changing modes never touches the host desktop. */
#include "w32_history.h"
#include "w32_windows.h"
#include "present.h"

typedef struct { u32 bits,width,height,hz; } Mode;
static Mode active;
static u32 mouse[3]={6,10,1},speed=10,saver;
static const char device[]="\\\\.\\DISPLAY1";

void w_state_display(Snapshot *s)
{
    SAVE(active); SAVE(mouse); SAVE(speed); SAVE(saver);
}

/* A wide display mode keeps its own shape in play. Low modes such as 640x400
 * filled a 4:3 monitor, and a shape the player chose stands. */
void w_mode_shape(u32 width,u32 height)
{
    static f32 own;
    if (w_headless || w_replaying || host_fixed_clock() || (g_gfx.aspect_set && g_gfx.aspect!=own)) return;
    int wide=height>=600 && 3*width>4*height+height/8;
    if (!wide && !g_gfx.aspect_set) return;
    char text[32];
    snprintf(text,sizeof text,"%u:%u",wide ? width : 4u,wide ? height : 3u);
    f32 ratio;
    if (!gfx_aspect_parse(text,&ratio) || ratio==gfx_aspect()) return;
    if (gfx_set_aspect(text)) own=g_gfx.aspect;
}

static Mode current(void)
{
    return active.bits ? active : (Mode){32,w_width,w_height,60};
}

u32 w_display_cap(u32 index,u32 fallback)
{
    Mode m=current();
    if (index==8) return m.width;
    if (index==10) return m.height;
    if (index==116) return m.hz;
    return active.bits ? m.bits : fallback;
}

static void label(u32 p,int wide)
{
    for (u32 i=0;i<sizeof device;++i) {
        if (wide) wr16(p+2*i,(u8)device[i]);
        else wr8(p+i,(u8)device[i]);
    }
}

/* One list for the desktop and Direct3D, as a driver reports it: ascending,
 * in every shape a display commonly has. */
int w_mode(u32 index,u32 *w,u32 *h)
{
    static const u16 modes[][2]={{640,480},{800,600},{1024,768},{1280,720},{1280,960},{1280,1024},{1366,768},
        {1600,900},{1600,1200},{1920,1080},{1920,1200},{2560,1080},{2560,1440},{2560,1600},{3440,1440},{3840,2160}};
    if (index>=sizeof modes/sizeof *modes) return 0;
    *w=modes[index][0]; *h=modes[index][1];
    return 1;
}

static u32 enumerate(u32 index,u32 p,int wide)
{
    u32 offset=wide ? 64 : 0,header=wide ? 68 : 36;
    if (!p || rd16(p+header)<120+offset) return w_error(87);
    Mode m=current();
    if (index==ENUM_REGISTRY_SETTINGS) m=(Mode){32,w_width,w_height,60};
    else if (index!=ENUM_CURRENT_SETTINGS) {
        m=(Mode){index&1 ? 32 : 16,0,0,60};
        if (!w_mode(index/2,&m.width,&m.height)) return 0;
    }
    u32 size=rd16(p+header),limit=wide ? 220 : 156;
    memset(w_ptr(p,size<limit ? size : limit,1),0,size<limit ? size : limit);
    label(p,wide);
    wr16(p+header,size); wr16(p+header-4,0x401);
    wr32(p+header+4,DM_BITSPERPEL|DM_PELSWIDTH|DM_PELSHEIGHT|(size>=124+offset ? DM_DISPLAYFREQUENCY : 0));
    wr32(p+offset+104,m.bits); wr32(p+offset+108,m.width); wr32(p+offset+112,m.height);
    if (size>=124+offset) wr32(p+offset+120,m.hz);
    return 1;
}

static u32 change(u32 p,u32 flags,int wide)
{
    Mode m=current();
    if (!p) m=(Mode){0};
    else {
        u32 offset=wide ? 64 : 0,header=wide ? 68 : 36,size=rd16(p+header);
        if (size<116+offset) return (u32)DISP_CHANGE_BADPARAM;
        u32 fields=rd32(p+header+4);
        if (fields&DM_BITSPERPEL) m.bits=rd32(p+offset+104);
        if (fields&DM_PELSWIDTH) m.width=rd32(p+offset+108);
        if (fields&DM_PELSHEIGHT) m.height=rd32(p+offset+112);
        if (fields&DM_DISPLAYFREQUENCY) {
            if (size<124+offset) return (u32)DISP_CHANGE_BADPARAM;
            m.hz=rd32(p+offset+120);
            if (m.hz<=1) m.hz=60;
        }
        if (m.width<320 || m.width>8192 || m.height<200 || m.height>8192 || m.hz>360 ||
            (m.bits!=8 && m.bits!=16 && m.bits!=24 && m.bits!=32)) return (u32)DISP_CHANGE_BADMODE;
    }
    if (!(flags&CDS_TEST)) active=m;
    return DISP_CHANGE_SUCCESSFUL;
}

static void area(u32 p,Mode m)
{
    wr32(p,0); wr32(p+4,0); wr32(p+8,m.width); wr32(p+12,m.height);
}

u32 w_display_api(WApi api,const u32 *a)
{
    u32 x=a[0],y=a[1],p=a[2];
    Mode m=current();
    switch (api) {
    case A_GetSystemMetrics:
        switch (x) {
        case SM_CXSCREEN: case SM_CXFULLSCREEN: case SM_CXVIRTUALSCREEN: return m.width;
        case SM_CYSCREEN: case SM_CYFULLSCREEN: case SM_CYVIRTUALSCREEN: return m.height;
        case SM_CMONITORS: case SM_MOUSEPRESENT: case SM_MOUSEWHEELPRESENT: return 1;
        case SM_CMOUSEBUTTONS: return 3;
        default: return 0;
        }
    case A_MonitorFromWindow: return y || (x && w_lookup_window(x)) ? 1 : 0;
    case A_MonitorFromPoint: return p || (x<m.width && y<m.height) ? 1 : 0;
    case A_MonitorFromRect:
        return y || (x && (s32)rd32(x)<(s32)m.width && (s32)rd32(x+4)<(s32)m.height &&
                     (s32)rd32(x+8)>0 && (s32)rd32(x+12)>0) ? 1 : 0;
    case A_GetMonitorInfoA: case A_GetMonitorInfoW: {
        int wide=api==A_GetMonitorInfoW;
        if (x!=1 || !y || (rd32(y)!=40 && rd32(y)!=(wide ? 104u : 72u))) return w_error(87);
        area(y+4,m); area(y+20,m); wr32(y+36,1);
        if (rd32(y)>40) label(y+40,wide);
        return 1;
    }
    case A_EnumDisplaySettingsA: case A_EnumDisplaySettingsW: return enumerate(y,p,api==A_EnumDisplaySettingsW);
    case A_ChangeDisplaySettingsA: case A_ChangeDisplaySettingsW: return change(x,y,api==A_ChangeDisplaySettingsW);
    default: break;
    }
    if (x==SPI_SETSCREENSAVEACTIVE) { saver=!!y; return 1; }
    if (x==SPI_SETMOUSESPEED && p && p<=20) { speed=p; return 1; }
    if (!p) return w_error(87);
    switch (x) {
    case SPI_GETMOUSE: memcpy(w_ptr(p,12,1),mouse,12); break;
    case SPI_SETMOUSE: memcpy(mouse,w_ptr(p,12,0),12); break;
    case SPI_GETMOUSESPEED: wr32(p,speed); break;
    case SPI_GETWORKAREA: area(p,m); break;
    case SPI_GETSCREENSAVEACTIVE: wr32(p,saver); break;
    case SPI_GETWHEELSCROLLLINES: wr32(p,3); break;
    case SPI_GETKEYBOARDSPEED: wr32(p,31); break;
    case SPI_GETKEYBOARDDELAY: wr32(p,1); break;
    default: return w_error(87);
    }
    return 1;
}
