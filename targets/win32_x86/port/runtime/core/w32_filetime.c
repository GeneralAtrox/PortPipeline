#include <windows.h>
#include "w32_history.h"

/* UTC for both SYSTEMTIME and local FILETIME. A fixed clock starts at 2000. */
#define YEAR_2000 125911584000000000ull
static u32 start; /* seconds after 2000 */

/* Games order saves from different launches by date, so live play starts at the
 * real one. A recording keeps it as its first input value. */
void w_start_date(void)
{
    FILETIME ft;
    u64 now;
    if (w_playback ? !session_marked("w32date1") : host_fixed_clock()) return;
    GetSystemTimeAsFileTime(&ft);
    memcpy(&now,&ft,8);
    session_mark("w32date1");
    start=session_clock(W_EVENT_VALUE,(u32)((now-YEAR_2000)/10000000),0);
}

u32 w_time(WApi api,const u32 *a)
{
    FILETIME ft;
    WORD date,time;
    switch (api) {
    case A_CompareFileTime: {
        u64 x,y;
        memcpy(&x,w_ptr(a[0],8,0),8); memcpy(&y,w_ptr(a[1],8,0),8);
        return x<y ? UINT32_MAX : x>y ? 1u : 0u;
    }
    case A_GetTimeZoneInformation:
        memset(w_ptr(a[0],172,1),0,172);
        memcpy(w_ptr(a[0]+4,8,1),L"UTC",8); return 0;
    case A_FileTimeToSystemTime: {
        SYSTEMTIME st;
        memcpy(&ft,w_ptr(a[0],8,0),8);
        if (!FileTimeToSystemTime(&ft,&st)) return w_error(87);
        memcpy(w_ptr(a[1],16,1),&st,16); return 1;
    }
    case A_GetSystemTime:
    case A_GetLocalTime: {
        u64 t=YEAR_2000+start*10000000ull+(u64)w_ms*10000;
        SYSTEMTIME st;
        memcpy(&ft,&t,8);
        FileTimeToSystemTime(&ft,&st);
        memcpy(w_ptr(a[0],16,1),&st,16); return 0;
    }
    case A_CoFileTimeToDosDateTime: case A_FileTimeToDosDateTime:
        memcpy(&ft,w_ptr(a[0],8,0),8);
        if (!FileTimeToDosDateTime(&ft,&date,&time)) return w_error(87);
        wr16(a[1],date); wr16(a[2],time); return 1;
    case A_DosDateTimeToFileTime:
        if (!DosDateTimeToFileTime((WORD)a[0],(WORD)a[1],&ft)) return w_error(87);
        memcpy(w_ptr(a[2],8,1),&ft,8); return 1;
    default:
        memmove(w_ptr(a[1],8,1),w_ptr(a[0],8,0),8); return 1;
    }
}
