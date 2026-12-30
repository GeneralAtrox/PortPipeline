/* Opaque handles carry an allocation generation and an interface tag.
   There is no native EOS client, token store, transport or online state. */
#include "eos.h"

static const char *const interfaces[]={
    "Platform","Auth","Connect","Achievements","Stats","Ecom","Lobby","Sessions","P2P",
    "Presence","Friends","UserInfo","Metrics","TitleStorage","PlayerDataStorage",
    "AntiCheatClient","AntiCheatServer","Reports","Sanctions","Mods","UI","RTC","KWS",
    "ProgressionSnapshot","Leaderboards","CustomInvites","RTCAudio"
};

static u64 token(Eos *s)
{
    return 0x50000000000ull+(++s->serial<<8);
}

static int version(Machine *m,u64 ptr,u32 max)
{
    if(!w_try_ptr(m,ptr,4,0)) return INVALID_PARAMETERS;
    u32 v=(u32)GET(ptr,4);
    return v && v<=max ? OK : INCOMPATIBLE_VERSION;
}

static void release(Platform *p)
{
    sdk_reset(&p->queue);
    memset(p->notice,0,sizeof p->notice);
    memset(p->search,0,sizeof p->search);
    p->handle=0;
}

static void complete(Machine *m,void *state,SdkCall call)
{
    Platform *p=state;
    u64 info=sdk_root(m,X_EOS)+offsetof(Eos,platforms)+
        call.kind*sizeof(Platform)+offsetof(Platform,info);
    /* Common Win64 callback prefix. All returned accounts, data and
       optional records are null on failure. */
    memset(p->info,0,sizeof p->info);
    p->info[0]=call.status;
    p->info[1]=call.data;
    w_call(m,call.pc,info,0,0,0);
}

static u64 platform(Machine *m,Platform *p,const char *name)
{
    u64 b=A(1),c=A(2);
    if(IS("EOS_Platform_Release")) release(p);
    else if(IS("EOS_Platform_Tick")) sdk_pump(m,&p->queue,p,complete);
    else if(IS("EOS_Platform_GetNetworkStatus")) return p->network;
    else if(IS("EOS_Platform_SetNetworkStatus")){
        if((u32)b>2) return INVALID_PARAMETERS;
        p->network=(u32)b?1:0; /* never advertise online */
    }else if(IS("EOS_Platform_GetApplicationStatus")) return p->application;
    else if(IS("EOS_Platform_SetApplicationStatus")){
        if((u32)b>3) return INVALID_PARAMETERS;
        p->application=(u32)b;
    }else if(IS("EOS_Platform_GetOverrideLocaleCode") || IS("EOS_Platform_GetOverrideCountryCode")){
        if(!w_try_ptr(m,c,4,1) || !w_try_ptr(m,b,1,1)) return INVALID_PARAMETERS;
        u32 cap=(u32)GET(c,4);
        PUT(c,4,1);
        if(!cap) return LIMIT_EXCEEDED;
        PUT(b,1,0);
        return NOT_FOUND;
    }else if(strstr(name,"Interface")){
        const char *suffix=name+sizeof("EOS_Platform_Get")-1;
        for(u32 i=0;i<sizeof interfaces/sizeof *interfaces;i++){
            size_t n=strlen(interfaces[i]);
            if(!strncmp(suffix,interfaces[i],n) && !strcmp(suffix+n,"Interface"))
                return p->handle+i;
        }
        return 0;
    }else return NOT_CONFIGURED;
    return OK;
}

static u64 notify(Machine *m,Eos *s,Platform *p,const char *name)
{
    const char *event=strstr(name,"Notify")+6;
    if(!strcmp(event,"AchievementsUnlockedV2")) event="AchievementsUnlocked";
    if(strstr(name,"_RemoveNotify")){
        for(int i=0;i<NOTICES;i++){
            Notice *r=p->notice+i;
            if(r->id==A(1) && r->handle==A(0) && !strcmp(r->event,event)) memset(r,0,sizeof *r);
        }
        return 0;
    }
    u32 latest=IS("EOS_Achievements_AddNotifyAchievementsUnlockedV2") ||
               IS("EOS_Lobby_AddNotifyRTCRoomConnectionChanged")?2:1;
    if(version(m,A(1),latest) || !guest_function(m,A(3))) return 0;
    for(int i=0;i<NOTICES;i++){
        Notice *r=p->notice+i;
        if(r->id) continue;
        size_t n=strlen(event)+1;
        if(n>sizeof r->event) return 0;
        memcpy(r->event,event,n);
        r->id=++s->notification;
        r->pc=A(3);r->data=A(2);r->handle=A(0);
        return r->id;
    }
    return 0;
}

/* Maximum accepted options version for each completion-bearing API.
   The Win64 callback and client-data slots are always R9 and R8. */
static u32 async_version(const char *name)
{
    static const struct { const char *symbol; u32 latest; } requests[]={
        {"Achievements_QueryDefinitions",3}, {"Achievements_QueryPlayerAchievements",2},
        {"Achievements_UnlockAchievements",1}, {"Auth_DeletePersistentAuth",2}, {"Auth_LinkAccount",1},
        {"Auth_Login",4}, {"Auth_Logout",1}, {"Connect_CreateDeviceId",1}, {"Connect_CreateUser",1},
        {"Connect_LinkAccount",1}, {"Connect_Login",2}, {"Connect_Logout",1},
        {"Connect_QueryExternalAccountMappings",1}, {"Connect_QueryProductUserIdMappings",2},
        {"Connect_VerifyIdToken",1}, {"Ecom_Checkout",2}, {"Ecom_QueryEntitlements",3},
        {"Ecom_QueryOffers",1}, {"Ecom_QueryOwnershipBySandboxIds",1}, {"Ecom_QueryOwnershipToken",2},
        {"Ecom_RedeemEntitlements",2}, {"Friends_AcceptInvite",1}, {"Friends_QueryFriends",1},
        {"Friends_RejectInvite",1}, {"Friends_SendInvite",1}, {"Leaderboards_QueryLeaderboardRanks",2},
        {"Leaderboards_QueryLeaderboardUserScores",2}, {"LobbySearch_Find",1}, {"Lobby_CreateLobby",10},
        {"Lobby_DestroyLobby",1}, {"Lobby_HardMuteMember",1}, {"Lobby_JoinLobby",5},
        {"Lobby_JoinLobbyById",3}, {"Lobby_JoinRTCRoom",1}, {"Lobby_KickMember",1}, {"Lobby_LeaveLobby",1},
        {"Lobby_LeaveRTCRoom",1}, {"Lobby_PromoteMember",1}, {"Lobby_QueryInvites",1},
        {"Lobby_RejectInvite",1}, {"Lobby_SendInvite",1}, {"Lobby_UpdateLobby",1},
        {"PlayerDataStorage_DeleteFile",1}, {"PlayerDataStorage_DuplicateFile",1},
        {"PlayerDataStorage_QueryFileList",2}, {"PlayerDataStorage_ReadFile",2},
        {"PlayerDataStorage_WriteFile",2}, {"Presence_QueryPresence",1}, {"Presence_SetPresence",1},
        {"RTCAudio_UpdateParticipantVolume",1}, {"RTCAudio_UpdateReceiving",1},
        {"RTCAudio_UpdateSending",1}, {"RTC_BlockParticipant",1}, {"RTC_JoinRoom",1}, {"RTC_LeaveRoom",1},
        {"Reports_SendPlayerBehaviorReport",2}, {"Sanctions_CreatePlayerSanctionAppeal",1},
        {"Sanctions_QueryActivePlayerSanctions",2}, {"SessionSearch_Find",2}, {"Sessions_DestroySession",1},
        {"Sessions_EndSession",1}, {"Sessions_JoinSession",2}, {"Sessions_RegisterPlayers",3},
        {"Sessions_RejectInvite",1}, {"Sessions_SendInvite",1}, {"Sessions_StartSession",1},
        {"Sessions_UnregisterPlayers",2}, {"Sessions_UpdateSession",1}, {"Stats_IngestStat",3},
        {"Stats_QueryStats",3}, {"TitleStorage_DeleteCache",1}, {"TitleStorage_QueryFileList",1},
        {"TitleStorage_ReadFile",2}, {"UI_ShowBlockPlayer",1}, {"UI_ShowFriends",1},
        {"UserInfo_QueryUserInfo",1}, {"UserInfo_QueryUserInfoByDisplayName",1}
    };
    for(u32 i=0;i<sizeof requests/sizeof *requests;i++)
        if(!strcmp(name+4,requests[i].symbol)) return requests[i].latest;
    return 0;
}

/* Only an actual platform or a matching family may operate on its queue. */
static Platform *owner(Eos *s,u64 handle,const char *name)
{
    if(!handle) return NULL;
    for(int i=0;i<PLATFORMS;i++){
        Platform *p=s->platforms+i;
        if(!p->handle) continue;
        u64 tag=handle-p->handle;
        if(tag<sizeof interfaces/sizeof *interfaces){
            const char *prefix=interfaces[tag];
            size_t n=strlen(prefix);
            if(!strncmp(name+4,prefix,n) && name[4+n]=='_') return p;
        }
        if((handle&255)==100 || (handle&255)==101){
            const char *prefix=(handle&255)==100?"EOS_LobbySearch_":"EOS_SessionSearch_";
            if(!strncmp(name,prefix,strlen(prefix)))
                for(int j=0;j<SEARCHES;j++) if(p->search[j]==handle) return p;
        }
    }
    return NULL;
}

static u64 search(Machine *m,Eos *s,Platform *p,const char *name)
{
    u64 out=A(2);
    if(!w_try_ptr(m,out,8,1)) return INVALID_PARAMETERS;
    PUT(out,8,0);
    if(!p) return INVALID_PARAMETERS;
    int error=version(m,A(1),1);
    if(error) return error;
    for(int i=0;i<SEARCHES;i++) if(!p->search[i]){
        p->search[i]=token(s)+(IS("EOS_Lobby_CreateLobbySearch")?100:101);
        PUT(out,8,p->search[i]);
        return OK;
    }
    return LIMIT_EXCEEDED;
}

static u64 global(Machine *m,Eos *s,const char *name)
{
    u64 a=A(0),b=A(1);
    if(IS("EOS_Initialize")){
        if(s->initialized) return ALREADY_CONFIGURED;
        int error=version(m,a,5);
        if(error) return error;
        s->initialized=1;
    }else if(IS("EOS_Shutdown")){
        if(!s->initialized) return NOT_CONFIGURED;
        for(int i=0;i<PLATFORMS;i++) release(s->platforms+i);
        s->initialized=s->used=0;
        s->container=s->logger=0;
    }else if(IS("EOS_Platform_Create")){
        if(!s->initialized || version(m,a,15)) return 0;
        for(int i=0;i<PLATFORMS;i++){
            Platform *p=s->platforms+i;
            if(p->handle || p->queue.running) continue;
            p->handle=token(s);
            p->network=1;p->application=3;
            return p->handle;
        }
        return 0;
    }else if(!s->initialized) return NOT_CONFIGURED;
    else if(IS("EOS_Logging_SetCallback")){
        if(a && !guest_function(m,a)) return INVALID_PARAMETERS;
        s->logger=a;
    }else if(IS("EOS_IntegratedPlatform_CreateIntegratedPlatformOptionsContainer")){
        if(!w_try_ptr(m,b,8,1)) return INVALID_PARAMETERS;
        PUT(b,8,0);
        int error=version(m,a,1);
        if(error) return error;
        if(s->container) return LIMIT_EXCEEDED;
        s->container=token(s);
        PUT(b,8,s->container);
    }else if(IS("EOS_IntegratedPlatformOptionsContainer_Release")){
        if(s->container==a) s->container=0;
    }else if(IS("EOS_IntegratedPlatformOptionsContainer_Add"))
        return a && a==s->container?NOT_CONFIGURED:INVALID_PARAMETERS;
    return OK;
}

u64 w_eos_offline(Machine *m,const char *name)
{
    Eos *s=extension(m,X_EOS,sizeof *s);
    if(!s) return 0;
    if(IS("EOS_Initialize") || IS("EOS_Shutdown") || IS("EOS_Platform_Create") ||
       strstr(name,"EOS_IntegratedPlatform") || strstr(name,"EOS_Logging_")) return global(m,s,name);
    if(IS("EOS_GetVersion") || IS("EOS_ByteArray_ToString") || strstr(name,"EOS_EResult_") ||
       strstr(name,"EOS_EpicAccountId_") || strstr(name,"EOS_ProductUserId_")) return eos_helper(m,s,name);
    u64 a=A(0),b=A(1),c=A(2);
    Platform *p=owner(s,a,name);
    if(strstr(name,"EOS_Platform_")){
        if(p) return platform(m,p,name);
        if(strstr(name,"Interface") || IS("EOS_Platform_GetNetworkStatus") ||
           IS("EOS_Platform_GetApplicationStatus") || IS("EOS_Platform_Tick") ||
           IS("EOS_Platform_Release")) return 0;
        return s->initialized?INVALID_PARAMETERS:NOT_CONFIGURED;
    }
    if(IS("EOS_RTC_GetAudioInterface")) return p?p->handle+26:0;
    if(strstr(name,"Notify")) return p?notify(m,s,p,name):0;
    if(strstr(name,"_Release")){
        if(p) for(int i=0;i<SEARCHES;i++) if(p->search[i]==a) p->search[i]=0;
        return 0;
    }
    if(IS("EOS_Lobby_CreateLobbySearch") || IS("EOS_Sessions_CreateSessionSearch")) return search(m,s,p,name);
    u32 latest=async_version(name);
    if(latest){
        int cache=IS("EOS_TitleStorage_DeleteCache");
        if(!p) return cache?INVALID_PARAMETERS:0;
        u32 error=version(m,b,latest);
        if(cache && error) return error;
        if(!error) error=IS("EOS_Auth_Logout") || IS("EOS_Connect_Logout")?INVALID_AUTH:NO_CONNECTION;
        if(!sdk_post(m,&p->queue,A(3),c,(u32)(p-s->platforms),error) && cache)
            return p->queue.count==SDK_CAPACITY?LIMIT_EXCEEDED:INVALID_PARAMETERS;
        /* DeleteCache reports queuing only. Transfers never return a handle. */
        return 0;
    }
    if(IS("EOS_PlayerDataStorage_GetFileMetadataCount") || IS("EOS_Lobby_IsRTCRoomConnected") ||
       IS("EOS_P2P_GetNextReceivedPacketSize")){
        if(!w_try_ptr(m,c,4,1)) return INVALID_PARAMETERS;
        PUT(c,4,0);
    }else if(strstr(name,"Count") || strstr(name,"_GetLoggedIn") || strstr(name,"_GetLoginStatus") ||
             strstr(name,"_GetAudio") || IS("EOS_Connect_GetExternalAccountMapping") ||
             IS("EOS_Presence_HasPresence") || IS("EOS_Friends_GetStatus") ||
             IS("EOS_Friends_GetFriendAtIndex") || IS("EOS_Friends_GetBlockedUserAtIndex") ||
             IS("EOS_LobbyDetails_GetLobbyOwner") || IS("EOS_LobbyDetails_GetMemberByIndex") ||
             IS("EOS_ActiveSession_GetRegisteredPlayerByIndex")) return 0;
    else if(strstr(name,"_Copy") || IS("EOS_Lobby_UpdateLobbyModification") ||
            IS("EOS_Sessions_CreateSessionModification") || IS("EOS_Sessions_UpdateSessionModification") ||
            IS("EOS_Presence_CreatePresenceModification")){
        u64 out=IS("EOS_Auth_CopyUserAuthToken")?A(3):c;
        if(!w_try_ptr(m,out,8,1)) return INVALID_PARAMETERS;
        PUT(out,8,0);
    }else if(IS("EOS_P2P_GetPacketQueueInfo")){
        if(!w_try_ptr(m,c,48,1)) return INVALID_PARAMETERS;
        memset(M(c,48),0,48);
    }else if(IS("EOS_P2P_ReceivePacket")){
        u64 channel=A(4),written=A(6);
        if(!w_try_ptr(m,c,8,1) || !w_try_ptr(m,channel,1,1) || !w_try_ptr(m,written,4,1))
            return INVALID_PARAMETERS;
        PUT(c,8,0);PUT(channel,1,0);PUT(written,4,0);
    }else if(IS("EOS_Connect_GetProductUserIdMapping") || IS("EOS_Lobby_GetInviteIdByIndex") ||
             IS("EOS_Lobby_GetRTCRoomName")){
        u64 len=A(3);
        if(!w_try_ptr(m,len,4,1) || !w_try_ptr(m,c,1,1)) return INVALID_PARAMETERS;
        if(GET(len,4)) PUT(c,1,0);
        PUT(len,4,0);
    }
    if(!s->initialized) return NOT_CONFIGURED;
    if(!p) return INVALID_PARAMETERS;
    return strstr(name,"EOS_Auth_") || strstr(name,"EOS_Connect_")?INVALID_AUTH:NO_CONNECTION;
}
