/* Independent signature cases from EOS SDK bindings and legacy ModioC.h.
   Tests call the dispatchers through the same ABI as generated IAT entries. */
static void all_requests(Machine *m,u64 p)
{
    u64 platform=EOS(Platform_Create,p,0,0,0);
    u64 rtc=EOS(Platform_GetRTCInterface,platform,0,0,0);
    u64 audio=EOS(RTC_GetAudioInterface,rtc,0,0,0);
    u64 a=EOS(Platform_GetLobbyInterface,platform,0,0,0);
    u64 b=EOS(Platform_GetSessionsInterface,platform,0,0,0);
    assert(!EOS(Lobby_CreateLobbySearch,a,p,p+80,0));
    assert(!EOS(Sessions_CreateSessionSearch,b,p,p+88,0));
    u64 lobby=GET(p+80,8),session=GET(p+88,8);
    u32 requests=0,notices=0;
#define CHECK_CALL(h,n) do { \
    u64 handle=(h); \
    assert(handle); \
    if(strstr(#n,"_AddNotify")){ \
        assert(EOS(n,handle,p,7,PC(10))); \
        notices++; \
    }else{ \
        requests++; \
        assert(!EOS(n,handle,p,requests,PC(10))); \
    } \
} while(0)
    CHECK_CALL(EOS(Platform_GetAchievementsInterface,platform,0,0,0),Achievements_AddNotifyAchievementsUnlockedV2);
    CHECK_CALL(EOS(Platform_GetAchievementsInterface,platform,0,0,0),Achievements_QueryDefinitions);
    CHECK_CALL(EOS(Platform_GetAchievementsInterface,platform,0,0,0),Achievements_QueryPlayerAchievements);
    CHECK_CALL(EOS(Platform_GetAchievementsInterface,platform,0,0,0),Achievements_UnlockAchievements);
    CHECK_CALL(EOS(Platform_GetAntiCheatClientInterface,platform,0,0,0),AntiCheatClient_AddNotifyClientIntegrityViolated);
    CHECK_CALL(EOS(Platform_GetAntiCheatClientInterface,platform,0,0,0),AntiCheatClient_AddNotifyMessageToPeer);
    CHECK_CALL(EOS(Platform_GetAntiCheatClientInterface,platform,0,0,0),AntiCheatClient_AddNotifyMessageToServer);
    CHECK_CALL(EOS(Platform_GetAntiCheatClientInterface,platform,0,0,0),AntiCheatClient_AddNotifyPeerActionRequired);
    CHECK_CALL(EOS(Platform_GetAntiCheatClientInterface,platform,0,0,0),AntiCheatClient_AddNotifyPeerAuthStatusChanged);
    CHECK_CALL(EOS(Platform_GetAntiCheatServerInterface,platform,0,0,0),AntiCheatServer_AddNotifyClientActionRequired);
    CHECK_CALL(EOS(Platform_GetAntiCheatServerInterface,platform,0,0,0),AntiCheatServer_AddNotifyClientAuthStatusChanged);
    CHECK_CALL(EOS(Platform_GetAntiCheatServerInterface,platform,0,0,0),AntiCheatServer_AddNotifyMessageToClient);
    CHECK_CALL(EOS(Platform_GetAuthInterface,platform,0,0,0),Auth_AddNotifyLoginStatusChanged);
    CHECK_CALL(EOS(Platform_GetAuthInterface,platform,0,0,0),Auth_DeletePersistentAuth);
    CHECK_CALL(EOS(Platform_GetAuthInterface,platform,0,0,0),Auth_LinkAccount);
    CHECK_CALL(EOS(Platform_GetAuthInterface,platform,0,0,0),Auth_Login);
    CHECK_CALL(EOS(Platform_GetAuthInterface,platform,0,0,0),Auth_Logout);
    CHECK_CALL(EOS(Platform_GetConnectInterface,platform,0,0,0),Connect_AddNotifyAuthExpiration);
    CHECK_CALL(EOS(Platform_GetConnectInterface,platform,0,0,0),Connect_AddNotifyLoginStatusChanged);
    CHECK_CALL(EOS(Platform_GetConnectInterface,platform,0,0,0),Connect_CreateDeviceId);
    CHECK_CALL(EOS(Platform_GetConnectInterface,platform,0,0,0),Connect_CreateUser);
    CHECK_CALL(EOS(Platform_GetConnectInterface,platform,0,0,0),Connect_LinkAccount);
    CHECK_CALL(EOS(Platform_GetConnectInterface,platform,0,0,0),Connect_Login);
    CHECK_CALL(EOS(Platform_GetConnectInterface,platform,0,0,0),Connect_Logout);
    CHECK_CALL(EOS(Platform_GetConnectInterface,platform,0,0,0),Connect_QueryExternalAccountMappings);
    CHECK_CALL(EOS(Platform_GetConnectInterface,platform,0,0,0),Connect_QueryProductUserIdMappings);
    CHECK_CALL(EOS(Platform_GetConnectInterface,platform,0,0,0),Connect_VerifyIdToken);
    CHECK_CALL(EOS(Platform_GetEcomInterface,platform,0,0,0),Ecom_Checkout);
    CHECK_CALL(EOS(Platform_GetEcomInterface,platform,0,0,0),Ecom_QueryEntitlements);
    CHECK_CALL(EOS(Platform_GetEcomInterface,platform,0,0,0),Ecom_QueryOffers);
    CHECK_CALL(EOS(Platform_GetEcomInterface,platform,0,0,0),Ecom_QueryOwnershipBySandboxIds);
    CHECK_CALL(EOS(Platform_GetEcomInterface,platform,0,0,0),Ecom_QueryOwnershipToken);
    CHECK_CALL(EOS(Platform_GetEcomInterface,platform,0,0,0),Ecom_RedeemEntitlements);
    CHECK_CALL(EOS(Platform_GetFriendsInterface,platform,0,0,0),Friends_AcceptInvite);
    CHECK_CALL(EOS(Platform_GetFriendsInterface,platform,0,0,0),Friends_AddNotifyBlockedUsersUpdate);
    CHECK_CALL(EOS(Platform_GetFriendsInterface,platform,0,0,0),Friends_AddNotifyFriendsUpdate);
    CHECK_CALL(EOS(Platform_GetFriendsInterface,platform,0,0,0),Friends_QueryFriends);
    CHECK_CALL(EOS(Platform_GetFriendsInterface,platform,0,0,0),Friends_RejectInvite);
    CHECK_CALL(EOS(Platform_GetFriendsInterface,platform,0,0,0),Friends_SendInvite);
    CHECK_CALL(EOS(Platform_GetLeaderboardsInterface,platform,0,0,0),Leaderboards_QueryLeaderboardRanks);
    CHECK_CALL(EOS(Platform_GetLeaderboardsInterface,platform,0,0,0),Leaderboards_QueryLeaderboardUserScores);
    CHECK_CALL(lobby,LobbySearch_Find);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_AddNotifyJoinLobbyAccepted);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_AddNotifyLeaveLobbyRequested);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_AddNotifyLobbyInviteAccepted);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_AddNotifyLobbyInviteReceived);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_AddNotifyLobbyInviteRejected);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_AddNotifyLobbyMemberStatusReceived);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_AddNotifyLobbyMemberUpdateReceived);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_AddNotifyLobbyUpdateReceived);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_AddNotifyRTCRoomConnectionChanged);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_CreateLobby);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_DestroyLobby);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_HardMuteMember);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_JoinLobby);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_JoinLobbyById);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_JoinRTCRoom);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_KickMember);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_LeaveLobby);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_LeaveRTCRoom);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_PromoteMember);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_QueryInvites);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_RejectInvite);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_SendInvite);
    CHECK_CALL(EOS(Platform_GetLobbyInterface,platform,0,0,0),Lobby_UpdateLobby);
    CHECK_CALL(EOS(Platform_GetP2PInterface,platform,0,0,0),P2P_AddNotifyIncomingPacketQueueFull);
    CHECK_CALL(EOS(Platform_GetP2PInterface,platform,0,0,0),P2P_AddNotifyPeerConnectionClosed);
    CHECK_CALL(EOS(Platform_GetP2PInterface,platform,0,0,0),P2P_AddNotifyPeerConnectionRequest);
    CHECK_CALL(EOS(Platform_GetPlayerDataStorageInterface,platform,0,0,0),PlayerDataStorage_DeleteFile);
    CHECK_CALL(EOS(Platform_GetPlayerDataStorageInterface,platform,0,0,0),PlayerDataStorage_DuplicateFile);
    CHECK_CALL(EOS(Platform_GetPlayerDataStorageInterface,platform,0,0,0),PlayerDataStorage_QueryFileList);
    CHECK_CALL(EOS(Platform_GetPlayerDataStorageInterface,platform,0,0,0),PlayerDataStorage_ReadFile);
    CHECK_CALL(EOS(Platform_GetPlayerDataStorageInterface,platform,0,0,0),PlayerDataStorage_WriteFile);
    CHECK_CALL(EOS(Platform_GetPresenceInterface,platform,0,0,0),Presence_AddNotifyOnPresenceChanged);
    CHECK_CALL(EOS(Platform_GetPresenceInterface,platform,0,0,0),Presence_QueryPresence);
    CHECK_CALL(EOS(Platform_GetPresenceInterface,platform,0,0,0),Presence_SetPresence);
    CHECK_CALL(audio,RTCAudio_AddNotifyAudioBeforeRender);
    CHECK_CALL(audio,RTCAudio_AddNotifyAudioBeforeSend);
    CHECK_CALL(audio,RTCAudio_AddNotifyAudioDevicesChanged);
    CHECK_CALL(audio,RTCAudio_AddNotifyAudioInputState);
    CHECK_CALL(audio,RTCAudio_AddNotifyAudioOutputState);
    CHECK_CALL(audio,RTCAudio_AddNotifyParticipantUpdated);
    CHECK_CALL(audio,RTCAudio_UpdateParticipantVolume);
    CHECK_CALL(audio,RTCAudio_UpdateReceiving);
    CHECK_CALL(audio,RTCAudio_UpdateSending);
    CHECK_CALL(EOS(Platform_GetRTCInterface,platform,0,0,0),RTC_AddNotifyDisconnected);
    CHECK_CALL(EOS(Platform_GetRTCInterface,platform,0,0,0),RTC_AddNotifyParticipantStatusChanged);
    CHECK_CALL(EOS(Platform_GetRTCInterface,platform,0,0,0),RTC_AddNotifyRoomStatisticsUpdated);
    CHECK_CALL(EOS(Platform_GetRTCInterface,platform,0,0,0),RTC_BlockParticipant);
    CHECK_CALL(EOS(Platform_GetRTCInterface,platform,0,0,0),RTC_JoinRoom);
    CHECK_CALL(EOS(Platform_GetRTCInterface,platform,0,0,0),RTC_LeaveRoom);
    CHECK_CALL(EOS(Platform_GetReportsInterface,platform,0,0,0),Reports_SendPlayerBehaviorReport);
    CHECK_CALL(EOS(Platform_GetSanctionsInterface,platform,0,0,0),Sanctions_CreatePlayerSanctionAppeal);
    CHECK_CALL(EOS(Platform_GetSanctionsInterface,platform,0,0,0),Sanctions_QueryActivePlayerSanctions);
    CHECK_CALL(session,SessionSearch_Find);
    CHECK_CALL(EOS(Platform_GetSessionsInterface,platform,0,0,0),Sessions_AddNotifyJoinSessionAccepted);
    CHECK_CALL(EOS(Platform_GetSessionsInterface,platform,0,0,0),Sessions_AddNotifyLeaveSessionRequested);
    CHECK_CALL(EOS(Platform_GetSessionsInterface,platform,0,0,0),Sessions_AddNotifySessionInviteAccepted);
    CHECK_CALL(EOS(Platform_GetSessionsInterface,platform,0,0,0),Sessions_AddNotifySessionInviteReceived);
    CHECK_CALL(EOS(Platform_GetSessionsInterface,platform,0,0,0),Sessions_DestroySession);
    CHECK_CALL(EOS(Platform_GetSessionsInterface,platform,0,0,0),Sessions_EndSession);
    CHECK_CALL(EOS(Platform_GetSessionsInterface,platform,0,0,0),Sessions_JoinSession);
    CHECK_CALL(EOS(Platform_GetSessionsInterface,platform,0,0,0),Sessions_RegisterPlayers);
    CHECK_CALL(EOS(Platform_GetSessionsInterface,platform,0,0,0),Sessions_RejectInvite);
    CHECK_CALL(EOS(Platform_GetSessionsInterface,platform,0,0,0),Sessions_SendInvite);
    CHECK_CALL(EOS(Platform_GetSessionsInterface,platform,0,0,0),Sessions_StartSession);
    CHECK_CALL(EOS(Platform_GetSessionsInterface,platform,0,0,0),Sessions_UnregisterPlayers);
    CHECK_CALL(EOS(Platform_GetSessionsInterface,platform,0,0,0),Sessions_UpdateSession);
    CHECK_CALL(EOS(Platform_GetStatsInterface,platform,0,0,0),Stats_IngestStat);
    CHECK_CALL(EOS(Platform_GetStatsInterface,platform,0,0,0),Stats_QueryStats);
    CHECK_CALL(EOS(Platform_GetTitleStorageInterface,platform,0,0,0),TitleStorage_DeleteCache);
    CHECK_CALL(EOS(Platform_GetTitleStorageInterface,platform,0,0,0),TitleStorage_QueryFileList);
    CHECK_CALL(EOS(Platform_GetTitleStorageInterface,platform,0,0,0),TitleStorage_ReadFile);
    CHECK_CALL(EOS(Platform_GetUIInterface,platform,0,0,0),UI_AddNotifyDisplaySettingsUpdated);
    CHECK_CALL(EOS(Platform_GetUIInterface,platform,0,0,0),UI_ShowBlockPlayer);
    CHECK_CALL(EOS(Platform_GetUIInterface,platform,0,0,0),UI_ShowFriends);
    CHECK_CALL(EOS(Platform_GetUserInfoInterface,platform,0,0,0),UserInfo_QueryUserInfo);
    CHECK_CALL(EOS(Platform_GetUserInfoInterface,platform,0,0,0),UserInfo_QueryUserInfoByDisplayName);
#undef CHECK_CALL
    assert(requests==77 && notices==41 && !GET(HITS+16,8));
    EOS(Platform_Tick,platform,0,0,0);
    assert(GET(HITS+16,8)==requests);
    PUT(p,4,99);
    EOS(Auth_Login,EOS(Platform_GetAuthInterface,platform,0,0,0),p,78,PC(10));
    PUT(p,4,1);
    EOS(Platform_Tick,platform,0,0,0);
    assert(GET(HITS+16,8)==78);
    EOS(Platform_Release,platform,0,0,0);

    static const struct { const char *symbol; u32 slot; } cases[]={
        {"modioAddMetadataKVP",4},
        {"modioAddMod",2},
        {"modioAddModDependencies",4},
        {"modioAddModImages",4},
        {"modioAddModLogo",3},
        {"modioAddModRating",3},
        {"modioAddModSketchfabLinks",4},
        {"modioAddModTags",4},
        {"modioAddModYoutubeLinks",4},
        {"modioDeleteMetadataKVP",4},
        {"modioDeleteModDependencies",4},
        {"modioDeleteModImages",4},
        {"modioDeleteModSketchfabLinks",4},
        {"modioDeleteModTags",4},
        {"modioDeleteModYoutubeLinks",4},
        {"modioDownloadModfilesById",3},
        {"modioDownloadSubscribedModfiles",2},
        {"modioEditMod",3},
        {"modioEmailExchange",2},
        {"modioEmailRequest",2},
        {"modioGalaxyAuth",3},
        {"modioGetAllMetadataKVP",2},
        {"modioGetAllModDependencies",2},
        {"modioGetAllModfiles",3},
        {"modioGetAllMods",2},
        {"modioGetAuthenticatedUser",1},
        {"modioGetGame",2},
        {"modioGetMod",2},
        {"modioGetModTags",2},
        {"modioGetUserEvents",2},
        {"modioGetUserModfiles",2},
        {"modioGetUserMods",2},
        {"modioGetUserRatings",2},
        {"modioGetUserSubscriptions",2},
        {"modioOculusAuth",8},
        {"modioSteamAuthEncoded",3},
        {"modioSubmitReport",6},
        {"modioSubscribeToMod",2},
        {"modioUnsubscribeFromMod",2},
    };
    for(u32 i=0;i<sizeof cases/sizeof *cases;i++){
        u32 slot=cases[i].slot;
        for(u32 j=4;j<=8;j++) ARG(j,j==slot?PC(11):0);
        call(m,w_modio_offline,cases[i].symbol,i+1,slot==1?PC(11):0,
             slot==2?PC(11):0,slot==3?PC(11):0);
    }
    assert(!GET(HITS+24,8));
    MOD(Process,0,0,0,0);
    assert(GET(HITS+24,8)==sizeof cases/sizeof *cases);
}
