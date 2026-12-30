/* Discord RPC has no transport. RunCallbacks delivers one disconnect per
   initialization. A replacement registration supersedes any pending one. */
#include "extensions.h"

typedef struct Presence {
    u64 disconnect,message;
    u32 pending,dispatching;
} Presence;

u64 w_presence_offline(Machine *m,const char *name)
{
    if(name[0]=='?'){
        if(strstr(name,"UserControl@") || strstr(name,"setConfiguration@")) return 1;
        return 0; /* Ansel unavailable. No camera or session changes. */
    }
    Presence *p=extension(m,X_PRESENCE,sizeof *p);
    if(!p) return 0;
    if(IS("Discord_Initialize")){
        p->pending=0;p->disconnect=0;
        if(!A(1)) return 0;
        if(!w_try_ptr(m,A(1),16,0)) return failed(m,87);
        u64 cb=GET(A(1)+8,8);
        if(cb && !guest_function(m,cb)) return failed(m,87);
        p->disconnect=cb;p->pending=cb!=0;
    }else if(IS("Discord_RunCallbacks") && p->pending && !p->dispatching){
        static const char offline[]="Discord RPC offline";
        if(!p->message) p->message=w_copy(m,offline,sizeof offline);
        if(!p->message) return failed(m,8);
        p->pending=0;p->dispatching=1;
        w_call(m,p->disconnect,1,p->message,0,0);
        p->dispatching=0;
    }
    /* Presence updates and clears cannot publish anything. */
    return 0;
}
