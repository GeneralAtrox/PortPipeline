/* The guest C locale collates code units. No host _locale_t crosses the ABI. */
#include "ucrt.h"
#include <ctype.h>
#include <wctype.h>

static u64 transform(Machine *m,u32 step)
{
    u64 dst=A(0),src=A(1),cap=A(2);
    u64 n=uc_length(m,src,m->capacity/step,step);
    if(n>=m->capacity/step || (cap && !uc_range(m,dst,step*(n<cap?n+1:cap),1)))
        return uc_fail(m,EINVAL,BAD64);
    if(cap){
        u64 bytes=step*(n<cap?n+1:cap);
        memmove(M(dst,bytes),R(src,bytes),bytes);
    }
    return n;
}
u64 uc_classification(Machine *m,const char *name)
{
    u64 a=A(0),b=A(1),count=A(2);
    if(IS("_memicmp")){
        if(!count) return 0;
        if(!uc_range(m,a,count,0) || !uc_range(m,b,count,0)) return uc_fail(m,EINVAL,INT_MAX);
        return (u32)_memicmp(R(a,count),R(b,count),count);
    }
    if(IS("_strxfrm_l") || IS("_wcsxfrm_l")) return transform(m,name[1]=='w'?2:1);
    if(IS("_strcoll_l") || IS("_wcscoll_l")){
        if(!a || !b) return uc_fail(m,EINVAL,INT_MAX);
        return (u32)(name[1]=='w'?wcscmp(w_wide(m,a),w_wide(m,b)):strcmp(STR(a),STR(b)));
    }
    wint_t w=(wint_t)a;
    if(IS("_towlower_l")) return towlower(w);
    if(IS("_iswalpha_l")) return (u32)iswalpha(w);
    if(IS("_iswcntrl_l")) return (u32)iswcntrl(w);
    if(IS("_iswdigit_l")) return (u32)iswdigit(w);
    if(IS("_iswlower_l")) return (u32)iswlower(w);
    if(IS("_iswprint_l")) return (u32)iswprint(w);
    if(IS("_iswpunct_l")) return (u32)iswpunct(w);
    if(IS("_iswspace_l")) return (u32)iswspace(w);
    if(IS("_iswupper_l")) return (u32)iswupper(w);
    if(IS("_iswxdigit_l")) return (u32)iswxdigit(w);
    int c=(int)a;
    if(IS("_tolower_l") || IS("_toupper_l"))
        return U(0)>255?U(0):(u32)(IS("_tolower_l")?tolower(c):toupper(c));
    if(U(0)>255) return 0;
    return (u32)(IS("ispunct")?ispunct(c):_isctype(c,(int)b));
}
