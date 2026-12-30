/* en-US, UTC and the same virtual epoch as GetSystemTime. Only pure NLS
   conversions receive host pointers, never guest callback addresses. */
#include "extensions.h"
#include <windows.h>

static const wchar_t *locale(Machine *m,u64 address)
{
    if(!address || address==BAD64) return L"en-US";
    const wchar_t *s=w_wide(m,address);
    return !_wcsicmp(s,L"!x-sys-default-locale")?L"en-US":s;
}
static u32 lcid(u32 id)
{
    return !id || id==LOCALE_USER_DEFAULT || id==LOCALE_SYSTEM_DEFAULT?0x409:id;
}
static u64 result(Machine *m,int n){return n?(u32)n:failed(m,GetLastError());}
static wchar_t *wide_out(Machine *m,u64 p,u32 n){return n?(wchar_t *)M(p,2ull*n):NULL;}
static u64 number(Machine *m,int money)
{
    u64 src=A(2),fmt=A(3),out=A(4);
    u32 cap=U(5),flags=U(1);
    if(!src || (cap && !out) || cap>0x100000 || (fmt && flags)) return failed(m,87);
    const wchar_t *loc=locale(m,A(0)),*input=w_wide(m,src);
    wchar_t *dest=wide_out(m,out,cap);
    if(!fmt) flags|=LOCALE_NOUSEROVERRIDE;
    if(money){
        CURRENCYFMTW f;
        if(fmt){
            memcpy(&f,R(fmt,sizeof f),sizeof f);
            if(!f.lpDecimalSep || !f.lpThousandSep || !f.lpCurrencySymbol) return failed(m,87);
            f.lpDecimalSep=w_wide(m,(u64)f.lpDecimalSep);
            f.lpThousandSep=w_wide(m,(u64)f.lpThousandSep);
            f.lpCurrencySymbol=w_wide(m,(u64)f.lpCurrencySymbol);
        }
        return result(m,GetCurrencyFormatEx(loc,flags,input,fmt?&f:NULL,dest,(int)cap));
    }
    NUMBERFMTW f;
    if(fmt){
        memcpy(&f,R(fmt,sizeof f),sizeof f);
        if(!f.lpDecimalSep || !f.lpThousandSep) return failed(m,87);
        f.lpDecimalSep=w_wide(m,(u64)f.lpDecimalSep);
        f.lpThousandSep=w_wide(m,(u64)f.lpThousandSep);
    }
    return result(m,GetNumberFormatEx(loc,flags,input,fmt?&f:NULL,dest,(int)cap));
}
static u64 format(Machine *m,int date,int wide)
{
    SYSTEMTIME st;
    if(A(2)) memcpy(&st,R(A(2),16),16);
    else{
        u64 ticks=133444736000000000ull+10000ull*m->d.ms;
        FILETIME ft;
        memcpy(&ft,&ticks,8);
        if(!FileTimeToSystemTime(&ft,&st)) return failed(m,87);
    }
    u32 id=lcid(U(0)),flags=U(1),cap=U(5);
    u64 fmt=A(3),out=A(4);
    if(cap>0x100000 || (cap && !out)) return failed(m,87);
    if(!fmt) flags|=LOCALE_NOUSEROVERRIDE;
    if(wide){
        const wchar_t *f=fmt?w_wide(m,fmt):NULL;
        wchar_t *dest=wide_out(m,out,cap);
        return result(m,date?GetDateFormatW(id,flags,&st,f,dest,(int)cap):
                            GetTimeFormatW(id,flags,&st,f,dest,(int)cap));
    }
    const char *f=fmt?STR(fmt):NULL;
    char *dest=cap?(char *)M(out,cap):NULL;
    return result(m,date?GetDateFormatA(id,flags,&st,f,dest,(int)cap):
                         GetTimeFormatA(id,flags,&st,f,dest,(int)cap));
}
static u64 zone(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("GetDynamicTimeZoneInformationEffectiveYears")){
        if(!a || !b || !c) return 87;
        PUT(b,4,0);PUT(c,4,0);return 0;
    }
    DYNAMIC_TIME_ZONE_INFORMATION utc;
    memset(&utc,0,sizeof utc);
    wcscpy(utc.StandardName,L"Coordinated Universal Time");
    wcscpy(utc.DaylightName,utc.StandardName);wcscpy(utc.TimeZoneKeyName,L"UTC");
    if(IS("EnumDynamicTimeZoneInformation")){
        if(U(0)) return ERROR_NO_MORE_ITEMS;
        if(!b) return 87;
        memcpy(M(b,sizeof utc),&utc,sizeof utc);return 0;
    }
    if(IS("GetTimeZoneInformationForYear")){
        if(!c) return failed(m,87);
        if(b) memcpy(&utc,R(b,sizeof utc),sizeof utc);
        memcpy(M(c,sizeof(TIME_ZONE_INFORMATION)),&utc,sizeof(TIME_ZONE_INFORMATION));return 1;
    }
    if(!a){failed(m,87);return TIME_ZONE_ID_INVALID;}
    memcpy(M(a,sizeof utc),&utc,sizeof utc);return TIME_ZONE_ID_UNKNOWN;
}
static u64 languages(Machine *m)
{
    u64 count=A(1),out=A(2),size=A(3);
    int id=(U(0)&MUI_LANGUAGE_ID)!=0;
    if(!count || !size || (id && (U(0)&MUI_LANGUAGE_NAME))) return failed(m,87);
    u32 n=id?6:7,cap=(u32)GET(size,4);
    PUT(count,4,1);PUT(size,4,n);
    if(!out) return 1;
    if(cap<n) return failed(m,122);
    memcpy(M(out,2*n),id?L"0409\0":L"en-US\0",2*n);return 1;
}
static u64 copy_text(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1);
    if(!a || !b) return failed(m,87);
    int wide=IS("lstrcpynW");
    u32 cap=IS("lstrcpyA")?INT_MAX:U(2),unit=wide?2:1;
    if(!cap || cap>INT_MAX) return a;
    u32 n=0;
    while(n+1<cap && GET(b+(u64)n*unit,unit)) n++;
    if(n) memmove(M(a,(u64)n*unit),R(b,(u64)n*unit),(u64)n*unit);
    PUT(a+(u64)n*unit,unit,0);return a;
}
u64 w_calendar(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2),d=A(3);
    if(IS("GetCurrencyFormatEx") || IS("GetNumberFormatEx")) return number(m,IS("GetCurrencyFormatEx"));
    if(IS("GetDateFormatA") || IS("GetTimeFormatA") || IS("GetDateFormatW") || IS("GetTimeFormatW"))
        return format(m,name[3]=='D',IS("GetDateFormatW") || IS("GetTimeFormatW"));
    if(IS("TzSpecificLocalTimeToSystemTime")){
        if(!b || !c) return failed(m,87);
        TIME_ZONE_INFORMATION tz={0};
        if(a) memcpy(&tz,R(a,sizeof tz),sizeof tz);
        SYSTEMTIME input,output;
        memcpy(&input,R(b,16),16);
        if(!TzSpecificLocalTimeToSystemTime(&tz,&input,&output)) return failed(m,GetLastError());
        memcpy(M(c,16),&output,16);return 1;
    }
    if(strstr(name,"TimeZone")) return zone(m,name);
    if(IS("GetSystemTimeAdjustment")){
        if(!a || !b || !c) return failed(m,87);
        PUT(a,4,156250);PUT(b,4,156250);PUT(c,4,1);return 1;
    }
    if(IS("CompareFileTime")){
        u64 x=GET(a,8),y=GET(b,8);
        return x==y?0:x<y?0xffffffffu:1;
    }
    if(IS("FileTimeToLocalFileTime")){
        if(!a || !b) return failed(m,87);
        PUT(b,8,GET(a,8));return 1;
    }
    if(IS("FileTimeToDosDateTime")){
        if(!a || !b || !c) return failed(m,87);
        return result(m,FileTimeToDosDateTime((FILETIME *)R(a,8),(WORD *)M(b,2),(WORD *)M(c,2)));
    }
    if(IS("CompareStringOrdinal")){
        int n=(int)b,k=(int)d;
        if(!a || !c || n< -1 || k< -1) return failed(m,87);
        const wchar_t *x=n<0?w_wide(m,a):(wchar_t *)R(a,2ull*U(1));
        const wchar_t *y=k<0?w_wide(m,c):(wchar_t *)R(c,2ull*U(3));
        return result(m,CompareStringOrdinal(x,n,y,k,!!U(4)));
    }
    if(IS("GetCPInfoExW")){
        if(!c) return failed(m,87);
        u32 cp=U(0)==CP_OEMCP?437:!U(0) || U(0)==CP_THREAD_ACP?1252:U(0);
        CPINFOEXW info={0};
        if(!GetCPInfoExW(cp,U(1),&info)) return failed(m,GetLastError());
        memcpy(M(c,sizeof info),&info,sizeof info);return 1;
    }
    if(IS("GetThreadLocale") || IS("GetUserDefaultUILanguage")) return 0x409;
    if(IS("GetUserPreferredUILanguages")) return languages(m);
    if(IS("GetUserGeoID")) return U(0)==GEOCLASS_NATION?244:0xffffffffu;
    if(IS("GetGeoInfoW")){
        if(U(3)>65536 || (d && !c)) return failed(m,87);
        return result(m,GetGeoInfoW((GEOID)a,(GEOTYPE)b,wide_out(m,c,U(3)),(int)d,
                                    A(4)?(LANGID)A(4):0x409));
    }
    if(IS("EnumSystemLocalesA")){
        if(!a) return failed(m,87);
        u64 s=w_copy(m,"00000409",9);
        if(!s) return failed(m,8);
        w_call(m,a,s,0,0,0);w_free(m,s);return 1;
    }
    if(IS("LocaleNameToLCID")) return result(m,(int)LocaleNameToLCID(locale(m,a),U(1)));
    if(IS("LCIDToLocaleName") || IS("ResolveLocaleName") || IS("VerLanguageNameW")){
        if(U(2)>65536 || (U(2) && !b)) return failed(m,87);
        wchar_t *output=wide_out(m,b,U(2));
        if(IS("VerLanguageNameW")) return VerLanguageNameW(U(0),output,U(2));
        return result(m,IS("ResolveLocaleName")?ResolveLocaleName(locale(m,a),output,(int)c):
                        LCIDToLocaleName(lcid(U(0)),output,(int)c,U(3)));
    }
    return copy_text(m,name);
}
