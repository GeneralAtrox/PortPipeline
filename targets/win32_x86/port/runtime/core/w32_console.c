#include "w32_history.h"
#include "w32.h"

static u32 control,allocated,cursor,shape[]={25,1};
static u16 text[2000],attributes[2000];

void w_ctrl(u32 event)
{
    if (control) w_callback(control,&event,1,0);
}

static u32 ids[3]={1,2,3}, mode[3]={7,3,3};

u32 w_console(WApi api,const u32 *a)
{
    if (api==A_AllocConsole) {
        if (allocated) return w_error(5);
        allocated=1; return 1;
    }
    if (api==A_FreeConsole) { allocated=0; return 1; }
    if (api==A_GetNumberOfConsoleInputEvents) {
        if (a[0]!=ids[0]) return w_error(6);
        wr32(a[1],0); return 1;
    }
    if (api==A_GetStdHandle || api==A_SetStdHandle) {
        u32 index=(0u-a[0])-10;
        if (index>=3) return w_error(87);
        if (api==A_GetStdHandle) return ids[index];
        ids[index]=a[1]; return 1;
    }
    if (api==A_SetConsoleCtrlHandler) { control=a[1] ? a[0] : 0; return 1; }
    if (api==A_GetFileType && w_handle(a[0],W_FILE)) return 1;
    if (a[0]<1 || a[0]>3) return w_error(6);
    if (api==A_GetFileType) return 2;
    if (api==A_GetConsoleMode) { wr32(a[1],mode[a[0]-1]); return 1; }
    if (api==A_SetConsoleMode) { mode[a[0]-1]=a[1]; return 1; }
    if (api==A_GetConsoleScreenBufferInfo) {
        u16 info[]={80,25,(u16)cursor,(u16)(cursor>>16),7,0,0,79,24,80,25};
        memcpy(w_ptr(a[1],22,1),info,22); return 1;
    }
    if (api==A_GetConsoleCursorInfo) { memcpy(w_ptr(a[1],8,1),shape,8); return 1; }
    if (api==A_SetConsoleCursorInfo) {
        if (!rd32(a[1]) || rd32(a[1])>100) return w_error(87);
        memcpy(shape,w_ptr(a[1],8,0),8); return 1;
    }
    if (api==A_SetConsoleCursorPosition) {
        if ((a[1]&65535)>=80 || (a[1]>>16)>=25) return w_error(87);
        cursor=a[1]; return 1;
    }
    if (api==A_FillConsoleOutputCharacterA || api==A_WriteConsoleOutputCharacterA ||
        api==A_FillConsoleOutputAttribute) {
        u32 x=a[3]&65535,y=a[3]>>16;
        if (x>=80 || y>=25) return w_error(87);
        u32 start=x+80*y,n=2000-start;
        if (n>a[2]) n=a[2];
        for (u32 i=0;i<n;++i) {
            if (api==A_FillConsoleOutputAttribute) attributes[start+i]=(u16)a[1];
            else text[start+i]=(u8)(api==A_WriteConsoleOutputCharacterA ? rd8(a[1]+i) : a[1]);
        }
        if (a[4]) wr32(a[4],n);
        return 1;
    }
    if (api==A_PeekConsoleInputA) { wr32(a[3],0); return 1; }
    if (api==A_WriteConsoleW) {
        if (a[2]>0x7fffffff) return w_error(87);
        for (u32 i=0;i<a[2];++i) {
            u32 value=rd16(a[1]+2*i);
            if (!w_replaying) fputc(value<128 ? (int)value : '?',stderr);
        }
        if (a[3]) wr32(a[3],a[2]);
        return 1;
    }
    if (api==A_ReadConsoleW || api==A_ReadConsoleA || api==A_ReadConsoleInputW || api==A_ReadConsoleInputA) { wr32(a[3],0); return w_error(38); }
    u32 n=w_replaying ? a[2] : a[2] ? (u32)fwrite(w_ptr(a[1],a[2],0),1,a[2],stderr) : 0;
    if (a[3]) wr32(a[3],n);
    return n==a[2];
}

void w_state_console(Snapshot *s)
{
    SAVE(text); SAVE(attributes); SAVE(cursor); SAVE(shape);
    SAVE(control); SAVE(allocated);
    SAVE(ids);
    SAVE(mode);
}
