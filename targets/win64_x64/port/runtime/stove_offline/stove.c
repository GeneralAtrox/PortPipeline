/* Legacy PCSDK. The C entry points return nontrivial C++ Result objects
   through RCX. CallbackResult::GetResult has this in RCX, result in RDX.
   Guest objects contain a private value tag, never a native C++ pointer. */
#include "sdk_queue.h"

enum { SUCCESS=0,BAD_ARGUMENT=5,BASE_REQUIRED=16,NOT_INITIALIZED=17,
       RESULT_TAG=0x53545600,INIT=1,RESTART,GAME,URL };
typedef struct Stove {
    SdkQueue queue;
    u32 attempts,pending;
    u64 callback[32],empty[32];
    wchar_t message[48];
} Stove;

static u64 result(Machine *m,u64 out,u32 code)
{
    if(!w_try_ptr(m,out,8,1)) return failed(m,87);
    PUT(out,8,RESULT_TAG|code);
    return out;
}

static u32 status(Machine *m,u64 self)
{
    if(!w_try_ptr(m,self,8,0) || (GET(self,8)&~255ull)!=RESULT_TAG) return BAD_ARGUMENT;
    return (u32)GET(self,1);
}

static void deliver(Machine *m,void *state,SdkCall call)
{
    Stove *s=state;
    u64 base=sdk_root(m,X_STOVE),info=base+offsetof(Stove,callback);
    if(call.kind==INIT && s->pending) s->pending--;
    memset(s->callback,0,sizeof s->callback);
    memset(s->empty,0,sizeof s->empty);
    result(m,info,call.status);
    /* Launcher unavailable. A launch check must never authorize play.
       Single-record callbacks receive an empty by-value argument, arrays
       are null and their counts zero. */
    u64 arg=call.kind==RESTART?1:call.data?base+offsetof(Stove,empty):0;
    w_call(m,call.pc,info,arg,0,0);
}

static u64 methods(Machine *m,const char *name)
{
    u64 self=A(0),base=sdk_root(m,X_STOVE);
    if(!strncmp(name,"??0",3) || !strncmp(name,"??1",3)){
        if(!w_try_ptr(m,self,8,1)) return failed(m,87);
        PUT(self,8,0);
        return self;
    }
    if(!strncmp(name,"?GetResult@",11)) return result(m,A(1),status(m,self));
    if(!strncmp(name,"?GetResultCode@",15)) return status(m,self);
    if(!strncmp(name,"?IsSuccessful@",14)) return status(m,self)==SUCCESS;
    if(!strncmp(name,"?GetErrorMessage@",17)) return base+offsetof(Stove,message);
    if(strstr(name,"QEBAPEB_WXZ")) return base+offsetof(Stove,empty);
    /* No identity, session, sign-in, achievement, ranking or stat values.
       Configuration setters retain no application keys or credentials. */
    return 0;
}

u64 w_stove_offline(Machine *m,const char *name)
{
    Stove *s=extension(m,X_STOVE,sizeof *s);
    if(!s) return 0;
    static const wchar_t reason[]=L"STOVE client unavailable offline";
    memcpy(s->message,reason,sizeof reason);
    if(*name=='?') return methods(m,name);
    u64 a=A(0),b=A(1),c=A(2);
    if(IS("Base_RunCallback") || IS("Base_RunCallbackWithTimeout"))
        sdk_pump(m,&s->queue,s,deliver);
    else if(IS("Base_RestartAppIfNecessary")) return 1;
    else if(IS("Base_RestartAppIfNecessaryAsync"))
        sdk_post(m,&s->queue,c,0,RESTART,NOT_INITIALIZED);
    else if(IS("Base_Initialize")){
        s->attempts++;
        if(sdk_post(m,&s->queue,b,0,INIT,w_try_ptr(m,a,8,0)?NOT_INITIALIZED:BAD_ARGUMENT))
            s->pending++;
    }else if(IS("Base_UnInitialize")){
        sdk_reset(&s->queue);
        s->attempts=s->pending=0;
        return result(m,a,NOT_INITIALIZED);
    }else if(IS("Base_OpenExternalUrl")) sdk_post(m,&s->queue,b,0,URL,NOT_INITIALIZED);
    else if(IS("GameSupport_AllAchievement")) sdk_post(m,&s->queue,a,0,GAME,BASE_REQUIRED);
    else if(IS("GameSupport_ModifyStat")) sdk_post(m,&s->queue,c,1,GAME,BASE_REQUIRED);
    else if(IS("GameSupport_Achievement") || IS("GameSupport_Stat") || IS("GameSupport_Rank"))
        sdk_post(m,&s->queue,b,!IS("GameSupport_Rank"),GAME,BASE_REQUIRED);
    else if(strstr(name,"_GetVersion")){
        static const wchar_t version[]=L"0.0.0-offline";
        if((u32)c<sizeof version/sizeof *version || !w_try_ptr(m,b,sizeof version,1))
            return result(m,a,BAD_ARGUMENT);
        memcpy(M(b,sizeof version),version,sizeof version);
        return result(m,a,SUCCESS);
    }else{
        if(IS("Base_GetAccessToken") && (u32)c && w_try_ptr(m,b,2,1)) PUT(b,2,0);
        if(IS("GameSupport_UnInitialize")){
            for(u32 i=0;i<s->queue.count;i++){
                SdkCall *item=s->queue.pending+(s->queue.head+i)%SDK_CAPACITY;
                if(item->kind==GAME) item->pc=0;
            }
        }
        return result(m,a,!strncmp(name,"Base_",5)?NOT_INITIALIZED:BASE_REQUIRED);
    }
    return 0;
}
