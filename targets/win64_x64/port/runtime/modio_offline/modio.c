/* Legacy C SDK. ModioResponse and the non-array payloads are passed by
   value, hence by address under the Microsoft x64 ABI. */
#include "sdk_queue.h"
#include <windows.h>

enum { REQUEST,VALUE,EVENT,DOWNLOAD,UPLOAD,UNAVAILABLE=503 };
typedef struct Modio {
    SdkQueue queue;
    u64 event,download,upload;
    u32 initialized,paused,interval[2];
    u64 response[8],empty[128];
    char reason[32];
} Modio;

static void deliver(Machine *m,void *state,SdkCall call)
{
    Modio *s=state;
    u64 base=sdk_root(m,X_MODIO),response=base+offsetof(Modio,response);
    if(call.kind==DOWNLOAD || call.kind==UPLOAD){
        w_call(m,call.pc,UNAVAILABLE,call.data,0,0);
        return;
    }
    memset(s->response,0,sizeof s->response);
    memset(s->empty,0,sizeof s->empty);
    /* code, zero result counts, ModioError at +24 with no fields. */
    PUT(response,4,UNAVAILABLE);
    PUT(response+24,4,UNAVAILABLE);
    PUT(response+32,8,base+offsetof(Modio,reason));
    if(call.kind==EVENT) w_call(m,call.pc,response,0,0,0);
    else w_call(m,call.pc,call.data,response,call.kind==VALUE?base+offsetof(Modio,empty):0,0);
}

static void cancel(Modio *s,u32 kind,u64 id,int all)
{
    for(u32 i=0;i<s->queue.count;i++){
        SdkCall *item=s->queue.pending+(s->queue.head+i)%SDK_CAPACITY;
        if(item->kind==kind && (all || item->data==id)) item->pc=0;
    }
}

static u64 listen(Machine *m,Modio *s,u64 *slot,u32 kind,u64 pc)
{
    if(pc && !guest_function(m,pc)) return failed(m,87);
    cancel(s,kind,0,1);
    *slot=pc;
    return 0;
}

static u64 convert(Machine *m,u64 src,u64 dest)
{
    /* No length parameter. Bound both walks, convert via fixed CP1252. */
    wchar_t wide[4096];
    for(int n=0;n<4096;n++){
        u8 *ch=w_try_ptr(m,src+n,1,0);
        if(!ch) return failed(m,87);
        if(*ch) continue;
        int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,
            (const char *)w_try_ptr(m,src,n+1,0),n+1,wide,4096);
        if(!count) return failed(m,1113);
        int size=WideCharToMultiByte(1252,0,wide,count,NULL,0,NULL,NULL);
        char *out=(char *)w_try_ptr(m,dest,size,1);
        if(!size || !out) return failed(m,122);
        WideCharToMultiByte(1252,0,wide,count,out,size,NULL,NULL);
        return 0;
    }
    return failed(m,122);
}

static u64 clear_value(Machine *m,u64 value,u32 bytes)
{
    if(!w_try_ptr(m,value,bytes,1)) return failed(m,87);
    memset(M(value,bytes),0,bytes);
    return value;
}

static int request(Machine *m,Modio *s,const char *name)
{
    /* Explicit callback positions. Never treat an arbitrary trailing
       pointer, token, filter or string as executable code. */
    static const struct { const char *name; u32 arg,kind; } requests[]={
        {"GetAuthenticatedUser",1,VALUE},{"GetGame",2,VALUE},{"GetMod",2,VALUE},
        {"AddMod",2,VALUE},{"EditMod",3,VALUE},{"SubscribeToMod",2,VALUE},
        {"EmailRequest",2,REQUEST},{"EmailExchange",2,REQUEST},{"GalaxyAuth",3,REQUEST},
        {"OculusAuth",8,REQUEST},{"SteamAuthEncoded",3,REQUEST},{"SubmitReport",6,REQUEST},
        {"UnsubscribeFromMod",2,REQUEST},{"AddModRating",3,REQUEST},{"AddModLogo",3,REQUEST},
        {"DownloadModfilesById",3,REQUEST},{"DownloadSubscribedModfiles",2,REQUEST},
        {"GetAllMods",2,REQUEST},{"GetAllMetadataKVP",2,REQUEST},{"GetAllModDependencies",2,REQUEST},
        {"GetAllModfiles",3,REQUEST},{"GetModTags",2,REQUEST},{"GetUserEvents",2,REQUEST},
        {"GetUserModfiles",2,REQUEST},{"GetUserMods",2,REQUEST},{"GetUserRatings",2,REQUEST},
        {"GetUserSubscriptions",2,REQUEST},{"AddMetadataKVP",4,REQUEST},{"DeleteMetadataKVP",4,REQUEST},
        {"AddModDependencies",4,REQUEST},{"DeleteModDependencies",4,REQUEST},{"AddModImages",4,REQUEST},
        {"DeleteModImages",4,REQUEST},{"AddModSketchfabLinks",4,REQUEST},{"DeleteModSketchfabLinks",4,REQUEST},
        {"AddModTags",4,REQUEST},{"DeleteModTags",4,REQUEST},{"AddModYoutubeLinks",4,REQUEST},
        {"DeleteModYoutubeLinks",4,REQUEST}
    };
    for(u32 i=0;i<sizeof requests/sizeof *requests;i++) if(!strcmp(name+5,requests[i].name)){
        sdk_post(m,&s->queue,A(requests[i].arg),A(0),requests[i].kind,UNAVAILABLE);
        return 1;
    }
    return 0;
}

u64 w_modio_offline(Machine *m,const char *name)
{
    Modio *s=extension(m,X_MODIO,sizeof *s);
    if(!s) return 0;
    u64 a=A(0),b=A(1);
    if(IS("windowsUTF8ToAnsi")) return convert(m,a,b);
    if(IS("modioInit")){
        if(!s->initialized){
            static const char reason[]="mod.io unavailable offline";
            memcpy(s->reason,reason,sizeof reason);
            s->initialized=1;
        }
        return 0;
    }
    if(IS("modioShutdown")){
        sdk_reset(&s->queue);
        memset(&s->event,0,sizeof *s - offsetof(Modio,event));
        return 0;
    }
    /* Creator/filter records have no allocations or list nodes offline.
       They can be copied by value and freed without host ownership. */
    if(IS("modioInitFilter") || IS("modioFreeFilter")) return clear_value(m,a,120);
    if(IS("modioInitModCreator") || IS("modioFreeModCreator") ||
       IS("modioInitModEditor") || IS("modioFreeModEditor")) return clear_value(m,a,80);
    if(IS("modioInitModfileCreator") || IS("modioFreeModfileCreator")) return clear_value(m,a,48);
    if(IS("modioGetCurrentUser")) return clear_value(m,a,80); /* hidden return buffer */
    if(IS("modioGetInstalledMod")) return clear_value(m,b,480);
    if(IS("modioGetModState")) return 1; /* MODIO_MOD_NOT_INSTALLED */
    if(!s->initialized) return failed(m,1247);
    if(IS("modioProcess")) sdk_pump(m,&s->queue,s,deliver);
    else if(IS("modioSetEventListener")) return listen(m,s,&s->event,EVENT,a);
    else if(IS("modioSetDownloadListener")) return listen(m,s,&s->download,DOWNLOAD,a);
    else if(IS("modioSetUploadListener")) return listen(m,s,&s->upload,UPLOAD,a);
    else if(IS("modioSetModEventsPollInterval")) s->interval[0]=(u32)a;
    else if(IS("modioSetUserEventsPollInterval")) s->interval[1]=(u32)a;
    else if(IS("modioPauseDownloads")) s->paused=1;
    else if(IS("modioResumeDownloads")) s->paused=0;
    else if(IS("modioCancelModDownload")) cancel(s,DOWNLOAD,(u32)a,0);
    else if(IS("modioPollEvents") && s->event) sdk_post(m,&s->queue,s->event,0,EVENT,UNAVAILABLE);
    else if(IS("modioDownloadMod") && s->download)
        sdk_post(m,&s->queue,s->download,(u32)a,DOWNLOAD,UNAVAILABLE);
    else if(IS("modioAddModfile") && s->upload)
        sdk_post(m,&s->queue,s->upload,(u32)a,UPLOAD,UNAVAILABLE);
    else if(!request(m,s,name) && IS("modioAuthenticateViaToken")) return failed(m,1231);
    /* Empty collections, no sign-in, subscription, rating or installation.
       Builder setters cannot affect a submitted request while offline. */
    return 0;
}
