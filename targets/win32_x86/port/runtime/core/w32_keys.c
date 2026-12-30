/* SDL USB usage to DIK (set 1, extended bit) and Win32 virtual key.
 * This table is independent of the recording host's keyboard layout. */
#include "w32.h"
#include "w32_windows.h"

static const u8 scan[]={
    0,0,0,0,30,48,46,32,18,33,34,35,23,36,37,38,
    50,49,24,25,16,19,31,20,22,47,17,45,21,44,2,3,
    4,5,6,7,8,9,10,11,28,1,14,15,57,12,13,26,
    27,43,43,39,40,41,51,52,53,58,59,60,61,62,63,64,
    65,66,67,68,87,88,183,70,197,210,199,201,211,207,209,205,
    203,208,200,69,181,55,74,78,156,79,80,81,75,76,77,71,
    72,73,82,83,86,221
};
static const u8 vk[]={
    0,0,0,0,65,66,67,68,69,70,71,72,73,74,75,76,
    77,78,79,80,81,82,83,84,85,86,87,88,89,90,49,50,
    51,52,53,54,55,56,57,48,13,27,8,9,32,189,187,219,
    221,220,220,186,222,192,188,190,191,20,112,113,114,115,116,117,
    118,119,120,121,122,123,44,145,19,45,36,33,46,35,34,39,
    37,40,38,144,111,106,109,107,13,97,98,99,100,101,102,103,
    104,105,96,110,226,93
};
static const u8 mods[]={29,42,56,219,157,54,184,220};
static const u8 modkeys[]={17,16,18,91,17,16,18,92};

void w_key(u32 code,u32 down)
{
    u32 dik,key;
    if (code>=224 && code<232) {
        dik=mods[code-224]; key=modkeys[code-224];
    } else if (code<sizeof scan && scan[code]) {
        dik=scan[code]; key=vk[code];
    } else return;
    w_pack_event(0,dik,down ? 128 : 0);
    w_post(down ? 0x100 : 0x101,key,1|((dik&127)<<16)|((dik&128)<<17)|(down ? 0 : 0xc0000000u));
}

/* Map the same US key set used by recorded SDL events. Host layout
 * and host input state must never influence playback. */
u32 w_map_key(WApi api,const u32 *a)
{
    (void)api;
    static const u8 sided[]={162,160,164,91,163,161,165,92};
    u32 code=a[0],mode=a[1];
    if (mode==2) return w_character(code,1u*(code>='A' && code<='Z'),0);
    if (mode>4 || code>65535) return 0;
    for (u32 i=0;i<sizeof scan+sizeof mods;++i) {
        int mod=i>=sizeof scan;
        u32 j=mod ? i-(u32)sizeof scan : i;
        u32 key=mod ? modkeys[j] : vk[j],dik=mod ? mods[j] : scan[j];
        if (!dik) continue;
        u32 specific=mod ? sided[j] : key;
        u32 full=(dik&127)|((dik&128) ? (dik==197 ? 0xe100u : 0xe000u) : 0);
        if (mode==0 || mode==4) {
            if (code==key || code==specific) return mode==4 ? full : dik&127;
        } else if (code==full || (code==(dik&127) && dik!=197 && dik!=181))
            return mode==3 ? specific : key;
    }
    return 0;
}

/* The WM_CHAR a key press produces on a US keyboard, or 0. Navigation and
 * function keys have codes in the ASCII range but type nothing. */
u32 w_character(u32 key,u32 shift,u32 ctrl)
{
    static const char oem[]=";=,-./`",upper[]=":+<_>?~",bracket[]="[\\]'",brace[]="{|}\"",digits[]=")!@#$%^&*(";
    if (key>='A' && key<='Z') return ctrl ? key-64 : shift ? key : key+32;
    if (key==8) return ctrl ? 127 : 8;
    if (key==13) return ctrl ? 10 : 13;
    if (key==27 || key==32) return key;
    if (ctrl) return 0;
    if (key==9) return 9;
    if (key>='0' && key<='9') return shift ? (u8)digits[key-'0'] : key;
    if (key>=96 && key<=111 && key!=108) return key-(key<106 ? 48 : 64);
    if (key>=186 && key<=192) return (u8)(shift ? upper : oem)[key-186];
    if (key>=219 && key<=222) return (u8)(shift ? brace : bracket)[key-219];
    return 0;
}
