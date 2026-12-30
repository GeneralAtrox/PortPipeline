/* Guest shell with no interactive desktop, shell extensions or property store. */
#include "w64.h"
#include <wchar.h>

u64 w_shell_items(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),c=A(2);
    const u32 invalid=0x80070057u,pointer=0x80004003u;
    if(IS("SHStrDupW")){
        if(!w_try_ptr(m,b,8,1)) return pointer;
        PUT(b,8,0);
        if(!a) return invalid;
        const wchar_t *s=w_wide(m,a);
        u64 p=w_copy(m,s,2*(wcslen(s)+1));
        PUT(b,8,p);return p?0:0x8007000eu;
    }
    if(IS("SHLoadIndirectString")){
        if(!a || !U(2) || !w_try_ptr(m,b,2ull*U(2),1)) return invalid;
        const wchar_t *s=w_wide(m,a);
        size_t len=wcslen(s);
        if(*s=='@' || len>=U(2)){
            int indirect=*s=='@';
            PUT(b,2,0);return indirect?0x80070002u:0x8007007au;
        }
        memmove(M(b,2*(len+1)),s,2*(len+1));return 0;
    }
    if(IS("SetCurrentProcessExplicitAppUserModelID")){
        if(!a || !GET(a,2) || wcslen(w_wide(m,a))>128) return invalid;
        u64 slot=m->d.scratch+W_APP_ID,old=GET(slot,8);
        const wchar_t *s=w_wide(m,a);
        u64 id=w_copy(m,s,2*(wcslen(s)+1));
        if(!id) return 0x8007000eu;
        PUT(slot,8,id);w_free(m,old);return 0;
    }
    if(IS("Shell_NotifyIconGetRect")){
        if(!w_try_ptr(m,a,40,0) || GET(a,4)!=40 || !w_try_ptr(m,b,16,1)) return invalid;
        return 0x80070490u;
    }
    int item=IS("SHCreateItemFromParsingName");
    u64 out=item?A(3):c;
    if(!w_try_ptr(m,out,8,1)) return pointer;
    PUT(out,8,0);
    if(!a || !(item?c:b)) return invalid;
    return 0x80004002u;
}
