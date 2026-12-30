/* Local SDK lifetime only. Reject remote operations synchronously so no
   successful async start can strand a caller waiting for an online event. */
#include "extensions.h"

typedef struct Lobby {
    u64 handle,error,invalid;
    u32 generation,ticks;
} Lobby;

u64 w_playfab_offline(Machine *m,const char *name)
{
    Lobby *p=extension(m,X_PLAYFAB,sizeof *p);
    u64 h=A(0),b=A(1),c=A(2);
    if(!p) return IS("PFMultiplayerGetErrorMessage")?0:0x8007000e;
    if(IS("PFMultiplayerGetErrorMessage")){
        static const char offline[]="PlayFab multiplayer unavailable offline";
        static const char invalid[]="Invalid PlayFab handle";
        if(U(0)==0x80070006){
            if(!p->invalid) p->invalid=w_copy(m,invalid,sizeof invalid);
            return p->invalid;
        }
        if(!p->error) p->error=w_copy(m,offline,sizeof offline);
        return p->error;
    }
    if(IS("PFMultiplayerInitialize")){
        if(!w_try_ptr(m,b,8,1)) return 0x80004003;
        PUT(b,8,0);
        if(!w_try_ptr(m,h,1,0) || !GET(h,1)) return 0x80070057;
        if(p->handle) return 0x800704df;
        p->handle=0x504600000000ull+(++p->generation);
        PUT(b,8,p->handle);
        return 0;
    }
    if(!h || h!=p->handle || !strncmp(name,"PFLobby",7)) return 0x80070006;
    if(IS("PFMultiplayerUninitialize")){
        p->handle=0;
        return 0;
    }
    if(IS("PFMultiplayerStartProcessingLobbyStateChanges")){
        if(!w_try_ptr(m,b,4,1) || !w_try_ptr(m,c,8,1)) return 0x80004003;
        p->ticks++;
        PUT(b,4,0);PUT(c,8,0);
        return 0;
    }
    if(IS("PFMultiplayerFinishProcessingLobbyStateChanges")) return U(1)?0x80070057:0;
    if(IS("PFMultiplayerCreateAndJoinLobby") || IS("PFMultiplayerJoinLobby")){
        if(A(5) && !w_try_ptr(m,A(5),8,1)) return 0x80004003;
        if(A(5)) PUT(A(5),8,0);
    }
    /* No token retained, listener started, or lobby allocated. */
    return 0x800704cf; /* ERROR_NETWORK_UNREACHABLE */
}
