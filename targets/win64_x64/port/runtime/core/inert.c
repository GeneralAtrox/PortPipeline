/* C++ interface objects of a service that has no backend here. A caller may
   use them without a null check, as the vendor's library always returns one.
   The objects and their tables are guest memory. */
#include "w64.h"
#include "inert.h"

enum { KINDS=3,SLOTS=48,BLOCK=SLOTS+1 };

u64 w_inert(Machine *m,u32 kind)
{
    u64 at=m->d.scratch+W_INERT,a=GET(at,8);
    if(!a){
        static const char text[]="offline\0the service is not available\0" "0.0.0";
        a=w_alloc(m,8*KINDS*BLOCK+sizeof text);
        if(!a) return 0;
        for(u32 i=0;i<KINDS;i++){
            u64 o=a+8*i*BLOCK;
            PUT(o,8,o+8);
            for(u32 k=0;k<SLOTS;k++) PUT(o+8+8*k,8,STREAMPROC+8*(INERT64+i*SLOTS+k));
        }
        memcpy(M(a+8*KINDS*BLOCK,sizeof text),text,sizeof text);
        PUT(at,8,a);
    }
    if(kind==INERT_VERSION) return a+8*KINDS*BLOCK+37;
    return kind<KINDS?a+8*kind*BLOCK:0;
}

u64 w_inert_method(Machine *m,u32 k)
{
    u32 kind=k/SLOTS,slot=k%SLOTS;
    u64 text=GET(m->d.scratch+W_INERT,8)+8*KINDS*BLOCK;
    if(kind==INERT_USER && slot==2){
        /* An 8-byte identifier returned through the caller's memory. */
        PUT(A(1),8,0);return A(1);
    }
    if(kind==INERT_ERROR) return slot==1?text:slot==2?text+8:0;
    return 0;
}
