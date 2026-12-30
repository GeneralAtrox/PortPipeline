#include "w64.h"
u64 w_winmm(Machine *m,const char *name)
{
    /* This virtual machine has no MIDI input endpoints. */
    if(IS("midiInGetNumDevs")) return 0;
    if(IS("midiInClose") || IS("midiInStart") || IS("midiInStop")) return 5;
    if(IS("midiInOpen")){
        if(!w_try_ptr(m,A(0),8,1)) return 11;
        PUT(A(0),8,0);return 2;
    }
    if(IS("midiInGetDevCapsA")) return U(2) && !w_try_ptr(m,A(1),U(2),1)?11:2;
    if(IS("midiInGetErrorTextA")){
        const char *text=U(0)==0?"No error":U(0)==2?"Bad device ID":U(0)==5?"Invalid handle":
                         U(0)==11?"Invalid parameter":NULL;
        if(!text) return 9;
        u32 cap=U(2);
        if(!cap || !w_try_ptr(m,A(1),cap,1)) return 11;
        size_t n=strlen(text);
        if(n>=cap) n=cap-1;
        memcpy(M(A(1),n+1),text,n);PUT(A(1)+n,1,0);return 0;
    }
    return IS("midiOutGetNumDevs")?0:2; /* MMSYSERR_BADDEVICEID */
}
