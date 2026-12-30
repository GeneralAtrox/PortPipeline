"""Exact Win64 service DLL identities from the Crucible import inventory."""

SERVICES = {}

# Explicit interface requests outside the measured 399 EOS imports.
EXTRA_GETTERS = frozenset('EOS_Platform_Get'+name+'Interface' for name in (
    'Mods', 'KWS', 'ProgressionSnapshot', 'CustomInvites', 'Platform'))


for symbol in '''
    ??0StovePCGameProfile@Base@PCSDK@Stove@@QEAA@XZ ??0StovePCGds@Base@PCSDK@Stove@@QEAA@XZ
    ??0StovePCInitializeParam@Base@PCSDK@Stove@@QEAA@XZ ??0StovePCSignin@Base@PCSDK@Stove@@QEAA@XZ
    ??0StovePCTraceHint@Base@PCSDK@Stove@@QEAA@XZ ??0StovePCUser@Base@PCSDK@Stove@@QEAA@XZ
    ??1CallbackResult@PCSDK@Stove@@QEAA@XZ ??1Result@PCSDK@Stove@@QEAA@XZ
    ??1StovePCGameProfile@Base@PCSDK@Stove@@QEAA@XZ ??1StovePCGds@Base@PCSDK@Stove@@QEAA@XZ
    ??1StovePCInitializeParam@Base@PCSDK@Stove@@QEAA@XZ ??1StovePCSignin@Base@PCSDK@Stove@@QEAA@XZ
    ??1StovePCTraceHint@Base@PCSDK@Stove@@QEAA@XZ ??1StovePCUser@Base@PCSDK@Stove@@QEAA@XZ
    ?GetAccountType@StovePCSignin@Base@PCSDK@Stove@@QEBAHXZ
    ?GetEmailVerify@StovePCSignin@Base@PCSDK@Stove@@QEBA_NXZ
    ?GetErrorMessage@CallbackResult@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetExternalError@CallbackResult@PCSDK@Stove@@QEBAHXZ
    ?GetGameUserId@StovePCUser@Base@PCSDK@Stove@@QEBA_KXZ
    ?GetLanguage@StovePCGds@Base@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetMemberNumber@StovePCUser@Base@PCSDK@Stove@@QEBA_KXZ
    ?GetNation@StovePCGds@Base@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetNationality@StovePCSignin@Base@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetNickname@StovePCUser@Base@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetPersonVerify@StovePCSignin@Base@PCSDK@Stove@@QEBA_NXZ
    ?GetProviderCode@StovePCSignin@Base@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetRefSessionId@StovePCTraceHint@Base@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetRefSourceType@StovePCTraceHint@Base@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetRegulation@StovePCGds@Base@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetResult@CallbackResult@PCSDK@Stove@@QEBA?AUResult@23@XZ ?GetResultCode@Result@PCSDK@Stove@@QEBAIXZ
    ?GetServiceProtocol@StovePCTraceHint@Base@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetSessionId@StovePCTraceHint@Base@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetTimeZone@StovePCGds@Base@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetUUID@StovePCTraceHint@Base@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetUtcOffset@StovePCGds@Base@PCSDK@Stove@@QEBAHXZ ?IsDefault@StovePCGds@Base@PCSDK@Stove@@QEBA_NXZ
    ?IsSuccessful@Result@PCSDK@Stove@@QEBA_NXZ
    ?SetApplicationKey@StovePCInitializeParam@Base@PCSDK@Stove@@QEAAXPEB_W@Z
    ?SetCharacterNumber@StovePCGameProfile@Base@PCSDK@Stove@@QEAAX_J@Z
    ?SetEnvironment@StovePCInitializeParam@Base@PCSDK@Stove@@QEAAXPEB_W@Z
    ?SetGameID@StovePCInitializeParam@Base@PCSDK@Stove@@QEAAXPEB_W@Z
    ?SetWorldId@StovePCGameProfile@Base@PCSDK@Stove@@QEAAXPEB_W@Z Base_GetAccessToken Base_GetGds
    Base_GetSignin Base_GetTraceHint Base_GetUser Base_GetVersion Base_Initialize Base_OpenExternalUrl
    Base_RestartAppIfNecessary Base_RestartAppIfNecessaryAsync Base_RunCallback Base_RunCallbackWithTimeout
    Base_SetGameProfile Base_SetLanguage Base_UnInitialize
'''.split():
    SERVICES['basesdk', symbol] = 'stove_offline'

for symbol in '''
    Achievements_AddNotifyAchievementsUnlockedV2 Achievements_CopyAchievementDefinitionByIndex
    Achievements_CopyAchievementDefinitionV2ByIndex Achievements_CopyPlayerAchievementByIndex
    Achievements_DefinitionV2_Release Achievements_Definition_Release
    Achievements_GetAchievementDefinitionCount Achievements_GetPlayerAchievementCount
    Achievements_PlayerAchievement_Release Achievements_QueryDefinitions Achievements_QueryPlayerAchievements
    Achievements_RemoveNotifyAchievementsUnlocked Achievements_UnlockAchievements ActiveSession_CopyInfo
    ActiveSession_GetRegisteredPlayerByIndex ActiveSession_GetRegisteredPlayerCount
    ActiveSession_Info_Release ActiveSession_Release AntiCheatClient_AddNotifyClientIntegrityViolated
    AntiCheatClient_AddNotifyMessageToPeer AntiCheatClient_AddNotifyMessageToServer
    AntiCheatClient_AddNotifyPeerActionRequired AntiCheatClient_AddNotifyPeerAuthStatusChanged
    AntiCheatClient_BeginSession AntiCheatClient_EndSession AntiCheatClient_ReceiveMessageFromPeer
    AntiCheatClient_ReceiveMessageFromServer AntiCheatClient_RegisterPeer
    AntiCheatClient_RemoveNotifyClientIntegrityViolated AntiCheatClient_RemoveNotifyMessageToPeer
    AntiCheatClient_RemoveNotifyMessageToServer AntiCheatClient_RemoveNotifyPeerActionRequired
    AntiCheatClient_RemoveNotifyPeerAuthStatusChanged AntiCheatClient_UnregisterPeer
    AntiCheatServer_AddNotifyClientActionRequired AntiCheatServer_AddNotifyClientAuthStatusChanged
    AntiCheatServer_AddNotifyMessageToClient AntiCheatServer_BeginSession AntiCheatServer_EndSession
    AntiCheatServer_ReceiveMessageFromClient AntiCheatServer_RegisterClient
    AntiCheatServer_RemoveNotifyClientActionRequired AntiCheatServer_RemoveNotifyClientAuthStatusChanged
    AntiCheatServer_RemoveNotifyMessageToClient AntiCheatServer_UnregisterClient
    Auth_AddNotifyLoginStatusChanged Auth_CopyIdToken Auth_CopyUserAuthToken Auth_DeletePersistentAuth
    Auth_GetLoggedInAccountByIndex Auth_GetLoggedInAccountsCount Auth_GetLoginStatus Auth_IdToken_Release
    Auth_LinkAccount Auth_Login Auth_Logout Auth_RemoveNotifyLoginStatusChanged Auth_Token_Release
    ByteArray_ToString Connect_AddNotifyAuthExpiration Connect_AddNotifyLoginStatusChanged
    Connect_CopyIdToken Connect_CopyProductUserExternalAccountByAccountType
    Connect_CopyProductUserExternalAccountByIndex Connect_CopyProductUserInfo Connect_CreateDeviceId
    Connect_CreateUser Connect_ExternalAccountInfo_Release Connect_GetExternalAccountMapping
    Connect_GetLoggedInUserByIndex Connect_GetLoggedInUsersCount Connect_GetLoginStatus
    Connect_GetProductUserExternalAccountCount Connect_GetProductUserIdMapping Connect_LinkAccount
    Connect_Login Connect_Logout Connect_QueryExternalAccountMappings Connect_QueryProductUserIdMappings
    Connect_RemoveNotifyAuthExpiration Connect_RemoveNotifyLoginStatusChanged Connect_VerifyIdToken
    EResult_IsOperationComplete EResult_ToString Ecom_CatalogItem_Release Ecom_CatalogOffer_Release
    Ecom_Checkout Ecom_CopyEntitlementByIndex Ecom_CopyItemById Ecom_CopyOfferByIndex
    Ecom_CopyOfferItemByIndex Ecom_CopyTransactionById Ecom_Entitlement_Release Ecom_GetEntitlementsCount
    Ecom_GetOfferCount Ecom_GetOfferItemCount Ecom_QueryEntitlements Ecom_QueryOffers
    Ecom_QueryOwnershipBySandboxIds Ecom_QueryOwnershipToken Ecom_RedeemEntitlements
    Ecom_Transaction_CopyEntitlementByIndex Ecom_Transaction_GetEntitlementsCount Ecom_Transaction_Release
    EpicAccountId_FromString EpicAccountId_IsValid EpicAccountId_ToString Friends_AcceptInvite
    Friends_AddNotifyBlockedUsersUpdate Friends_AddNotifyFriendsUpdate Friends_GetBlockedUserAtIndex
    Friends_GetBlockedUsersCount Friends_GetFriendAtIndex Friends_GetFriendsCount Friends_GetStatus
    Friends_QueryFriends Friends_RejectInvite Friends_RemoveNotifyBlockedUsersUpdate
    Friends_RemoveNotifyFriendsUpdate Friends_SendInvite GetVersion Initialize
    IntegratedPlatformOptionsContainer_Add IntegratedPlatformOptionsContainer_Release
    IntegratedPlatform_CreateIntegratedPlatformOptionsContainer Leaderboards_CopyLeaderboardRecordByIndex
    Leaderboards_CopyLeaderboardRecordByUserId Leaderboards_CopyLeaderboardUserScoreByIndex
    Leaderboards_CopyLeaderboardUserScoreByUserId Leaderboards_GetLeaderboardRecordCount
    Leaderboards_GetLeaderboardUserScoreCount Leaderboards_LeaderboardRecord_Release
    Leaderboards_LeaderboardUserScore_Release Leaderboards_QueryLeaderboardRanks
    Leaderboards_QueryLeaderboardUserScores LobbyDetails_CopyAttributeByIndex LobbyDetails_CopyInfo
    LobbyDetails_CopyMemberAttributeByIndex LobbyDetails_GetAttributeCount LobbyDetails_GetLobbyOwner
    LobbyDetails_GetMemberAttributeCount LobbyDetails_GetMemberByIndex LobbyDetails_GetMemberCount
    LobbyDetails_Info_Release LobbyDetails_Release LobbyModification_AddAttribute
    LobbyModification_AddMemberAttribute LobbyModification_Release LobbyModification_RemoveAttribute
    LobbyModification_RemoveMemberAttribute LobbyModification_SetBucketId LobbyModification_SetInvitesAllowed
    LobbyModification_SetMaxMembers LobbyModification_SetPermissionLevel LobbySearch_CopySearchResultByIndex
    LobbySearch_Find LobbySearch_GetSearchResultCount LobbySearch_Release LobbySearch_SetLobbyId
    LobbySearch_SetParameter LobbySearch_SetTargetUserId Lobby_AddNotifyJoinLobbyAccepted
    Lobby_AddNotifyLeaveLobbyRequested Lobby_AddNotifyLobbyInviteAccepted Lobby_AddNotifyLobbyInviteReceived
    Lobby_AddNotifyLobbyInviteRejected Lobby_AddNotifyLobbyMemberStatusReceived
    Lobby_AddNotifyLobbyMemberUpdateReceived Lobby_AddNotifyLobbyUpdateReceived
    Lobby_AddNotifyRTCRoomConnectionChanged Lobby_Attribute_Release Lobby_CopyLobbyDetailsHandle
    Lobby_CopyLobbyDetailsHandleByInviteId Lobby_CopyLobbyDetailsHandleByUiEventId Lobby_CreateLobby
    Lobby_CreateLobbySearch Lobby_DestroyLobby Lobby_GetInviteCount Lobby_GetInviteIdByIndex
    Lobby_GetRTCRoomName Lobby_HardMuteMember Lobby_IsRTCRoomConnected Lobby_JoinLobby Lobby_JoinLobbyById
    Lobby_JoinRTCRoom Lobby_KickMember Lobby_LeaveLobby Lobby_LeaveRTCRoom Lobby_PromoteMember
    Lobby_QueryInvites Lobby_RejectInvite Lobby_RemoveNotifyJoinLobbyAccepted
    Lobby_RemoveNotifyLeaveLobbyRequested Lobby_RemoveNotifyLobbyInviteAccepted
    Lobby_RemoveNotifyLobbyInviteReceived Lobby_RemoveNotifyLobbyInviteRejected
    Lobby_RemoveNotifyLobbyMemberStatusReceived Lobby_RemoveNotifyLobbyMemberUpdateReceived
    Lobby_RemoveNotifyLobbyUpdateReceived Lobby_RemoveNotifyRTCRoomConnectionChanged Lobby_SendInvite
    Lobby_UpdateLobby Lobby_UpdateLobbyModification Logging_SetCallback Logging_SetLogLevel
    Metrics_BeginPlayerSession Metrics_EndPlayerSession P2P_AcceptConnection
    P2P_AddNotifyIncomingPacketQueueFull P2P_AddNotifyPeerConnectionClosed P2P_AddNotifyPeerConnectionRequest
    P2P_CloseConnection P2P_CloseConnections P2P_GetNextReceivedPacketSize P2P_GetPacketQueueInfo
    P2P_ReceivePacket P2P_RemoveNotifyIncomingPacketQueueFull P2P_RemoveNotifyPeerConnectionClosed
    P2P_RemoveNotifyPeerConnectionRequest P2P_SendPacket P2P_SetPacketQueueSize P2P_SetRelayControl
    Platform_CheckForLauncherAndRestart Platform_Create Platform_GetAchievementsInterface
    Platform_GetAntiCheatClientInterface Platform_GetAntiCheatServerInterface Platform_GetApplicationStatus
    Platform_GetAuthInterface Platform_GetConnectInterface Platform_GetDesktopCrossplayStatus
    Platform_GetEcomInterface Platform_GetFriendsInterface Platform_GetLeaderboardsInterface
    Platform_GetLobbyInterface Platform_GetMetricsInterface Platform_GetNetworkStatus
    Platform_GetOverrideCountryCode Platform_GetOverrideLocaleCode Platform_GetP2PInterface
    Platform_GetPlayerDataStorageInterface Platform_GetPresenceInterface Platform_GetRTCInterface
    Platform_GetReportsInterface Platform_GetSanctionsInterface Platform_GetSessionsInterface
    Platform_GetStatsInterface Platform_GetTitleStorageInterface Platform_GetUIInterface
    Platform_GetUserInfoInterface Platform_Release Platform_SetApplicationStatus Platform_SetNetworkStatus
    Platform_Tick PlayerDataStorageFileTransferRequest_CancelRequest
    PlayerDataStorageFileTransferRequest_Release PlayerDataStorage_CopyFileMetadataAtIndex
    PlayerDataStorage_DeleteFile PlayerDataStorage_DuplicateFile PlayerDataStorage_FileMetadata_Release
    PlayerDataStorage_GetFileMetadataCount PlayerDataStorage_QueryFileList PlayerDataStorage_ReadFile
    PlayerDataStorage_WriteFile PresenceModification_DeleteData PresenceModification_Release
    PresenceModification_SetData PresenceModification_SetJoinInfo PresenceModification_SetRawRichText
    PresenceModification_SetStatus Presence_AddNotifyOnPresenceChanged Presence_CopyPresence
    Presence_CreatePresenceModification Presence_HasPresence Presence_Info_Release Presence_QueryPresence
    Presence_RemoveNotifyOnPresenceChanged Presence_SetPresence ProductUserId_FromString
    ProductUserId_IsValid ProductUserId_ToString RTCAudio_AddNotifyAudioBeforeRender
    RTCAudio_AddNotifyAudioBeforeSend RTCAudio_AddNotifyAudioDevicesChanged RTCAudio_AddNotifyAudioInputState
    RTCAudio_AddNotifyAudioOutputState RTCAudio_AddNotifyParticipantUpdated
    RTCAudio_GetAudioInputDeviceByIndex RTCAudio_GetAudioInputDevicesCount
    RTCAudio_GetAudioOutputDeviceByIndex RTCAudio_GetAudioOutputDevicesCount
    RTCAudio_RemoveNotifyAudioBeforeRender RTCAudio_RemoveNotifyAudioBeforeSend
    RTCAudio_RemoveNotifyAudioDevicesChanged RTCAudio_RemoveNotifyAudioInputState
    RTCAudio_RemoveNotifyAudioOutputState RTCAudio_RemoveNotifyParticipantUpdated RTCAudio_SendAudio
    RTCAudio_SetAudioInputSettings RTCAudio_SetAudioOutputSettings RTCAudio_UpdateParticipantVolume
    RTCAudio_UpdateReceiving RTCAudio_UpdateSending RTC_AddNotifyDisconnected
    RTC_AddNotifyParticipantStatusChanged RTC_AddNotifyRoomStatisticsUpdated RTC_BlockParticipant
    RTC_GetAudioInterface RTC_JoinRoom RTC_LeaveRoom RTC_RemoveNotifyDisconnected
    RTC_RemoveNotifyParticipantStatusChanged RTC_RemoveNotifyRoomStatisticsUpdated RTC_SetRoomSetting
    RTC_SetSetting Reports_SendPlayerBehaviorReport Sanctions_CopyPlayerSanctionByIndex
    Sanctions_CreatePlayerSanctionAppeal Sanctions_GetPlayerSanctionCount Sanctions_PlayerSanction_Release
    Sanctions_QueryActivePlayerSanctions SessionDetails_Attribute_Release SessionDetails_CopyInfo
    SessionDetails_CopySessionAttributeByIndex SessionDetails_GetSessionAttributeCount
    SessionDetails_Info_Release SessionDetails_Release SessionModification_AddAttribute
    SessionModification_Release SessionModification_RemoveAttribute SessionModification_SetBucketId
    SessionModification_SetHostAddress SessionModification_SetInvitesAllowed
    SessionModification_SetJoinInProgressAllowed SessionModification_SetMaxPlayers
    SessionModification_SetPermissionLevel SessionSearch_CopySearchResultByIndex SessionSearch_Find
    SessionSearch_GetSearchResultCount SessionSearch_Release SessionSearch_SetMaxResults
    SessionSearch_SetParameter SessionSearch_SetSessionId SessionSearch_SetTargetUserId
    Sessions_AddNotifyJoinSessionAccepted Sessions_AddNotifyLeaveSessionRequested
    Sessions_AddNotifySessionInviteAccepted Sessions_AddNotifySessionInviteReceived
    Sessions_CopyActiveSessionHandle Sessions_CopySessionHandleByInviteId
    Sessions_CopySessionHandleByUiEventId Sessions_CreateSessionModification Sessions_CreateSessionSearch
    Sessions_DestroySession Sessions_EndSession Sessions_IsUserInSession Sessions_JoinSession
    Sessions_RegisterPlayers Sessions_RejectInvite Sessions_RemoveNotifyJoinSessionAccepted
    Sessions_RemoveNotifyLeaveSessionRequested Sessions_RemoveNotifySessionInviteAccepted
    Sessions_RemoveNotifySessionInviteReceived Sessions_SendInvite Sessions_StartSession
    Sessions_UnregisterPlayers Sessions_UpdateSession Sessions_UpdateSessionModification Shutdown
    Stats_CopyStatByIndex Stats_CopyStatByName Stats_GetStatsCount Stats_IngestStat Stats_QueryStats
    Stats_Stat_Release TitleStorageFileTransferRequest_CancelRequest TitleStorageFileTransferRequest_Release
    TitleStorage_CopyFileMetadataAtIndex TitleStorage_DeleteCache TitleStorage_FileMetadata_Release
    TitleStorage_GetFileMetadataCount TitleStorage_QueryFileList TitleStorage_ReadFile UI_AcknowledgeEventId
    UI_AddNotifyDisplaySettingsUpdated UI_RemoveNotifyDisplaySettingsUpdated UI_SetToggleFriendsButton
    UI_ShowBlockPlayer UI_ShowFriends UserInfo_BestDisplayName_Release UserInfo_CopyBestDisplayName
    UserInfo_CopyBestDisplayNameWithPlatform UserInfo_CopyExternalUserInfoByIndex UserInfo_CopyUserInfo
    UserInfo_ExternalUserInfo_Release UserInfo_GetExternalUserInfoCount UserInfo_QueryUserInfo
    UserInfo_QueryUserInfoByDisplayName UserInfo_Release
'''.split():
    SERVICES['eossdk-win64-shipping', 'EOS_'+symbol] = 'eos_offline'

for symbol in '''
    ??0StovePCRankParams@GameSupport@PCSDK@Stove@@QEAA@XZ
    ??1StovePCAchievement@GameSupport@PCSDK@Stove@@QEAA@XZ
    ??1StovePCModifyStatValue@GameSupport@PCSDK@Stove@@QEAA@XZ
    ??1StovePCRankParams@GameSupport@PCSDK@Stove@@QEAA@XZ
    ??1StovePCStatFullId@GameSupport@PCSDK@Stove@@QEAA@XZ
    ?GetAchievedImageUrl@StovePCAchievement@GameSupport@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetAchievementId@StovePCAchievement@GameSupport@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetCondition@StovePCAchievement@GameSupport@PCSDK@Stove@@QEBAPEBUStovePCAchievementCondition@234@XZ
    ?GetCurrentValue@StovePCModifyStatValue@GameSupport@PCSDK@Stove@@QEBAHXZ
    ?GetCurrentValue@StovePCStat@GameSupport@PCSDK@Stove@@QEBAHXZ
    ?GetDefaultImageUrl@StovePCAchievement@GameSupport@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetDescription@StovePCAchievement@GameSupport@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetErrorMessage@StovePCModifyStatValue@GameSupport@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetGameId@StovePCStatFullId@GameSupport@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetGoalValue@StovePCAchievementCondition@GameSupport@PCSDK@Stove@@QEBAHXZ
    ?GetName@StovePCAchievement@GameSupport@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetNickname@StovePCRank@GameSupport@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetProfileImage@StovePCRank@GameSupport@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetRank@StovePCRank@GameSupport@PCSDK@Stove@@QEBAIXZ
    ?GetScore@StovePCRank@GameSupport@PCSDK@Stove@@QEBAHXZ
    ?GetStatFullId@StovePCStat@GameSupport@PCSDK@Stove@@QEBAPEBUStovePCStatFullId@234@XZ
    ?GetStatId@StovePCStatFullId@GameSupport@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetStatus@StovePCAchievement@GameSupport@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetType@StovePCAchievementCondition@GameSupport@PCSDK@Stove@@QEBAPEB_WXZ
    ?GetUpdatedAt@StovePCStat@GameSupport@PCSDK@Stove@@QEBA_KXZ
    ?GetValue@StovePCAchievement@GameSupport@PCSDK@Stove@@QEBAHXZ
    ?GetValueOperation@StovePCAchievementCondition@GameSupport@PCSDK@Stove@@QEBAPEB_WXZ
    ?IsUpdated@StovePCModifyStatValue@GameSupport@PCSDK@Stove@@QEBA_NXZ
    ?SetIncludeMyRank@StovePCRankParams@GameSupport@PCSDK@Stove@@QEAAX_N@Z
    ?SetLeaderBoardId@StovePCRankParams@GameSupport@PCSDK@Stove@@QEAAXPEB_W@Z
    ?SetPageIndex@StovePCRankParams@GameSupport@PCSDK@Stove@@QEAAXI@Z
    ?SetPageSize@StovePCRankParams@GameSupport@PCSDK@Stove@@QEAAXI@Z GameSupport_Achievement
    GameSupport_AllAchievement GameSupport_GetVersion GameSupport_Initialize GameSupport_ModifyStat
    GameSupport_Rank GameSupport_Stat GameSupport_UnInitialize
'''.split():
    SERVICES['gamesupportsdk', symbol] = 'stove_offline'

for symbol in '''
    IAP_CloseAllPopups IAP_GetVersion IAP_Initialize IAP_UnInitialize
'''.split():
    SERVICES['iapsdk', symbol] = 'stove_offline'

for symbol in '''
    modioAddFilterFieldValue modioAddFilterGreaterThanField modioAddFilterInField modioAddFilterLikeField
    modioAddFilterMaxField modioAddFilterMinField modioAddFilterNotEqualField modioAddFilterNotInField
    modioAddFilterNotLikeField modioAddFilterSmallerThanField modioAddMetadataKVP modioAddMod
    modioAddModCreatorTag modioAddModDependencies modioAddModImages modioAddModLogo modioAddModRating
    modioAddModSketchfabLinks modioAddModTags modioAddModYoutubeLinks modioAddModfile
    modioAuthenticateViaToken modioCancelModDownload modioDeleteMetadataKVP modioDeleteModDependencies
    modioDeleteModImages modioDeleteModSketchfabLinks modioDeleteModTags modioDeleteModYoutubeLinks
    modioDownloadMod modioDownloadModfilesById modioDownloadSubscribedModfiles modioEditMod
    modioEmailExchange modioEmailRequest modioFreeFilter modioFreeInstalledMod modioFreeModCreator
    modioFreeModEditor modioFreeModfileCreator modioFreeQueuedModDownload modioGalaxyAuth
    modioGetAllDownloadedMods modioGetAllDownloadedModsCount modioGetAllInstalledMods
    modioGetAllInstalledModsCount modioGetAllMetadataKVP modioGetAllModDependencies modioGetAllModfiles
    modioGetAllMods modioGetAuthenticatedUser modioGetCurrentUser modioGetCurrentUserModRating
    modioGetCurrentUserSubscriptions modioGetCurrentUserSubscriptionsCount modioGetGame modioGetInstalledMod
    modioGetMod modioGetModDownloadQueue modioGetModDownloadQueueCount modioGetModState modioGetModTags
    modioGetModfileUploadQueue modioGetModfileUploadQueueCount modioGetUserEvents modioGetUserModfiles
    modioGetUserMods modioGetUserRatings modioGetUserSubscriptions modioInit modioInitFilter
    modioInitModCreator modioInitModEditor modioInitModfileCreator modioInstallDownloadedMods
    modioIsCurrentUserSubscribed modioIsLoggedIn modioLogout modioOculusAuth modioPauseDownloads
    modioPollEvents modioPrioritizeModDownload modioProcess modioResumeDownloads modioSetDownloadListener
    modioSetEventListener modioSetFilterFullTextSearch modioSetFilterLimit modioSetFilterOffset
    modioSetFilterSort modioSetModCreatorDescription modioSetModCreatorHomepageURL modioSetModCreatorLogoPath
    modioSetModCreatorMaturityOption modioSetModCreatorMetadataBlob modioSetModCreatorName
    modioSetModCreatorNameid modioSetModCreatorSummary modioSetModCreatorVisible modioSetModEditorDescription
    modioSetModEditorHomepageURL modioSetModEditorMaturityOption modioSetModEditorMetadataBlob
    modioSetModEditorName modioSetModEditorNameid modioSetModEditorSummary modioSetModEditorVisible
    modioSetModEventsPollInterval modioSetModfileCreatorActive modioSetModfileCreatorChangelog
    modioSetModfileCreatorFilehash modioSetModfileCreatorPath modioSetModfileCreatorVersion
    modioSetUploadListener modioSetUserEventsPollInterval modioShutdown modioSteamAuthEncoded
    modioSubmitReport modioSubscribeToMod modioUninstallMod modioUnsubscribeFromMod windowsUTF8ToAnsi
'''.split():
    SERVICES['modio', symbol] = 'modio_offline'

for symbol in '''
    Ownership_GetVersion Ownership_Initialize Ownership_UnInitialize
'''.split():
    SERVICES['ownershipsdk', symbol] = 'stove_offline'

for symbol in '''
    PCBang_GetVersion PCBang_Initialize PCBang_UnInitialize
'''.split():
    SERVICES['pcbangsdk', symbol] = 'stove_offline'
