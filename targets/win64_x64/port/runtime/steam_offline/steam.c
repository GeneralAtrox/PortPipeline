/* Steam never becomes connected. Only the local connection-failure event
   is available to registered callbacks. There are no successful API calls
   from which a call result, user, server or ownership could be inferred. */
#include "extensions.h"

typedef struct Registration {
    u64 self,call,order;
    u32 id,server;
} Registration;
typedef struct Steam {
    Registration slots[128];
    u64 next,generation;
    u32 pending[2],running[2];
    u8 failure[8];
} Steam;

static void remove_callback(Machine *m,Steam *s,u64 self,u64 call)
{
    int retained=0;
    for(int j=0;j<128;j++){
        Registration *r=s->slots+j;
        if(r->self!=self) continue;
        if(r->call==call) memset(r,0,sizeof *r);
        else retained=1;
    }
    if(!retained && w_try_ptr(m,self,16,1)) PUT(self+8,1,GET(self+8,1)&~1ull);
}

static void pump(Machine *m,Steam *s,u32 server)
{
    if(s->running[server] || !s->pending[server]) return;
    s->running[server]=1;
    s->pending[server]=0;
    u64 cursor=0,limit=s->next;
    for(;;){
        Registration *next=NULL;
        for(int j=0;j<128;j++){
            Registration *r=s->slots+j;
            if(r->self && !r->call && r->server==server && r->id==102 &&
               r->order>cursor && r->order<=limit && (!next || r->order<next->order)) next=r;
        }
        if(!next) break;
        cursor=next->order;
        u64 self=next->self;
        if(!w_try_ptr(m,self,16,0)) continue;
        u64 vt=GET(self,8);
        /* The MS ABI orders the two overloaded Run methods in reverse
           declaration order. Slot zero is the three-argument call result. */
        if(!w_try_ptr(m,vt,16,0) || !guest_function(m,GET(vt+8,8))) continue;
        /* SteamServersConnectFailure_t: k_EResultNoConnection, no retry. */
        u64 event=GET(GET(m->d.scratch+W_EXTRAS,8)+8*X_STEAM,8)+offsetof(Steam,failure);
        PUT(event,8,3);
        w_call(m,GET(vt+8,8),self,event,0,0);
    }
    s->running[server]=0;
}

u64 w_steam_offline(Machine *m,const char *name)
{
    Steam *s=extension(m,X_STEAM,sizeof *s);
    if(!s) return 0;
    u64 a=A(0),b=A(1);
    u32 server=strstr(name,"GameServer")!=NULL;
    if(IS("SteamInternal_ContextInit")){
        /* The caller dereferences the returned cell even when signed out. */
        if(!w_try_ptr(m,a,24,1)) return 0;
        if(!s->generation) s->generation=1;
        if(GET(a+8,8)!=s->generation){
            PUT(a+8,8,s->generation);PUT(a+16,8,0);
            u64 init=GET(a,8);
            if(guest_function(m,init)) w_call(m,init,a+16,0,0,0);
        }
        return a+16;
    }
    if(IS("SteamAPI_Shutdown") || IS("SteamGameServer_Shutdown")){
        s->generation++;
        s->pending[server]=0;
        for(int j=0;j<128;j++){
            Registration *r=s->slots+j;
            if(r->self && r->server==server) remove_callback(m,s,r->self,r->call);
        }
    }else if(IS("SteamAPI_RunCallbacks") || IS("SteamGameServer_RunCallbacks")){
        pump(m,s,server);
    }else if(IS("SteamAPI_UnregisterCallback") || IS("SteamAPI_UnregisterCallResult")){
        if(a && (b || IS("SteamAPI_UnregisterCallback"))) remove_callback(m,s,a,IS("SteamAPI_UnregisterCallback")?0:b);
    }else if(IS("SteamAPI_RegisterCallback") || IS("SteamAPI_RegisterCallResult")){
        u64 call=IS("SteamAPI_RegisterCallResult")?b:0;
        if(!w_try_ptr(m,a,16,1) || (!call && IS("SteamAPI_RegisterCallResult"))) return failed(m,87);
        remove_callback(m,s,a,call);
        for(int j=0;j<128;j++) if(!s->slots[j].self){
            u32 flags=(u32)GET(a+8,1);
            if(!call) PUT(a+12,4,b);
            PUT(a+8,1,flags|1);
            s->slots[j]=(Registration){a,call,++s->next,(u32)GET(a+12,4),(flags>>1)&1};
            return 0;
        }
        return failed(m,8);
    }else if(IS("SteamAPI_Init") || IS("SteamInternal_GameServer_Init") ||
             IS("SteamInternal_SteamAPI_Init") || IS("SteamInternal_GameServer_Init_V2")){
        s->pending[server]=1;
        if(IS("SteamInternal_SteamAPI_Init") || IS("SteamInternal_GameServer_Init_V2")){
            u64 out=server?A(6):b;
            static const char reason[]="Steam client unavailable (offline)";
            if(w_try_ptr(m,out,sizeof reason,1)) memcpy(M(out,sizeof reason),reason,sizeof reason);
            return 2; /* k_ESteamAPIInitResult_NoSteamClient */
        }
    }
    /* No client restart, interface version or user handle available. */
    return 0;
}
