"""Optional service imports. DLL stems fold case, PE export names do not."""

from sdk64 import EXTRA_GETTERS, SERVICES

PACKS = {}

for symbol in '''
    GFSDK_Aftermath_DX11_CreateContextHandle
    GFSDK_Aftermath_DX11_Initialize
    GFSDK_Aftermath_GetShaderHash
    GFSDK_Aftermath_GetShaderHashForShaderInfo
    GFSDK_Aftermath_GetShaderHashSpirv
    GFSDK_Aftermath_GpuCrashDumpEditor_GetCrashDumpData
    GFSDK_Aftermath_GpuCrashDumpEditor_ResolveEventMarkers
    GFSDK_Aftermath_GpuCrashDump_CreateEditor
    GFSDK_Aftermath_GpuCrashDump_DestroyEditor
    GFSDK_Aftermath_GpuCrashDump_GetActiveShadersInfo
    GFSDK_Aftermath_GpuCrashDump_GetActiveShadersInfoCount
    GFSDK_Aftermath_GpuCrashDump_GetBaseInfo
    GFSDK_Aftermath_GpuCrashDump_GetDeviceInfo
    GFSDK_Aftermath_GpuCrashDump_GetEventMarkersInfo
    GFSDK_Aftermath_GpuCrashDump_GetEventMarkersInfoCount
    GFSDK_Aftermath_GpuCrashDump_GetPageFaultInfo
    GFSDK_Aftermath_GpuCrashDump_GetPageFaultResourceInfo
'''.split():
    PACKS['gfsdk_aftermath_lib.x64', symbol] = 'diagnostics'

for symbol in '''
    ?PxCreatePvd@physx@@YAPEAVPxPvd@1@AEAVPxFoundation@1@@Z
    ?PxDefaultPvdSocketTransportCreate@physx@@YAPEAVPxPvdTransport@1@PEBDHI@Z
'''.split():
    PACKS['pxpvdsdk_x64', symbol] = 'diagnostics'

for symbol in '''
    ?GetProfiler_CFG_E1_OD1_DI1_ML1_F1_DHT0_TF0_PH0@tracy@@YAAEAVProfiler@1@XZ
    ?GetThreadHandle@tracy@@YAIXZ
    ?GetToken_CFG_E1_OD1_DI1_ML1_F1_DHT0_TF0_PH0@tracy@@YAPEAUExplicitProducer@?$ConcurrentQueue@UQueueItem@tracy@@UConcurrentQueueDefaultTraits@moodycamel@2@@moodycamel@1@XZ
    ?InitAllocator@tracy@@YAXXZ
    ?IsProfilerStarted@tracy@@YA_NXZ
    ?ProfilerAllocatorAvailable@tracy@@YA_NXZ
    ?ProfilerAvailable@tracy@@YA_NXZ
    ?StartupProfiler@tracy@@YAXXZ
    ?rpfree@tracy@@YAXPEAX@Z
    ?rpmalloc@tracy@@YAPEAX_K@Z
    ___tracy_after_lock_lockable_ctx
    ___tracy_after_unlock_lockable_ctx
    ___tracy_alloc_srcloc
    ___tracy_announce_lockable_ctx
    ___tracy_before_lock_lockable_ctx
    ___tracy_custom_name_lockable_ctx
    ___tracy_emit_zone_begin_alloc
    ___tracy_emit_zone_end
    ___tracy_emit_zone_text
    ___tracy_terminate_lockable_ctx
'''.split():
    PACKS['tracyclient', symbol] = 'diagnostics'

for symbol in '''
    SteamAPI_GetHSteamUser
    SteamAPI_Init
    SteamAPI_RegisterCallResult
    SteamAPI_RegisterCallback
    SteamAPI_RestartAppIfNecessary
    SteamAPI_RunCallbacks
    SteamAPI_Shutdown
    SteamAPI_UnregisterCallResult
    SteamAPI_UnregisterCallback
    SteamGameServer_GetHSteamUser
    SteamGameServer_RunCallbacks
    SteamGameServer_Shutdown
    SteamInternal_ContextInit
    SteamInternal_FindOrCreateGameServerInterface
    SteamInternal_FindOrCreateUserInterface
    SteamInternal_GameServer_Init
    SteamInternal_GameServer_Init_V2
    SteamInternal_SteamAPI_Init
'''.split():
    PACKS['steam_api64', symbol] = 'steam_offline'

for symbol in '''
    PFLobbyForceRemoveMember
    PFLobbyGetConnectionString
    PFLobbyGetLobbyId
    PFLobbyGetLobbyProperty
    PFLobbyGetMemberConnectionStatus
    PFLobbyGetMemberProperty
    PFLobbyGetMemberPropertyKeys
    PFLobbyGetOwner
    PFLobbyLeave
    PFLobbyPostUpdate
    PFLobbySendInvite
    PFMultiplayerCreateAndJoinLobby
    PFMultiplayerFinishProcessingLobbyStateChanges
    PFMultiplayerGetErrorMessage
    PFMultiplayerInitialize
    PFMultiplayerJoinLobby
    PFMultiplayerSetEntityToken
    PFMultiplayerStartListeningForLobbyInvites
    PFMultiplayerStartProcessingLobbyStateChanges
    PFMultiplayerStopListeningForLobbyInvites
    PFMultiplayerUninitialize
'''.split():
    PACKS['playfabmultiplayerwin', symbol] = 'playfab_offline'

for symbol in '''
    ?addUserControl@ansel@@YA?AW4UserControlStatus@1@AEBUUserControlDesc@1@@Z
    ?isAnselAvailable@ansel@@YA_NXZ
    ?removeUserControl@ansel@@YA?AW4UserControlStatus@1@I@Z
    ?setConfiguration@ansel@@YA?AW4SetConfigurationStatus@1@AEBUConfiguration@1@@Z
    ?startSession@ansel@@YAXXZ
    ?stopSession@ansel@@YAXXZ
    ?updateCamera@ansel@@YAXAEAUCamera@1@@Z
'''.split():
    PACKS['anselsdk64', symbol] = 'presence_offline'

for symbol in '''
    Discord_ClearPresence
    Discord_Initialize
    Discord_RunCallbacks
    Discord_UpdatePresence
'''.split():
    PACKS['discord-rpc', symbol] = 'presence_offline'

for symbol in '''
    MFCreateAudioRendererActivate
    MFCreateDeviceSource
    MFCreateMediaSession
    MFCreateSampleGrabberSinkActivate
    MFCreateTopology
    MFCreateTopologyNode
    MFEnumDeviceSources
    MFGetService
'''.split():
    PACKS['mf', symbol] = 'media_foundation'

for symbol in '''
    MFCopyImage
    MFCreateAlignedMemoryBuffer
    MFCreateAsyncResult
    MFCreateAttributes
    MFCreateDXGIDeviceManager
    MFCreateEventQueue
    MFCreateMediaType
    MFCreateMemoryBuffer
    MFCreateSample
    MFCreateSourceResolver
    MFCreateWaveFormatExFromMFMediaType
    MFFrameRateToAverageTimePerFrame
    MFGetStrideForBitmapInfoHeader
    MFInvokeCallback
    MFPutWaitingWorkItem
    MFPutWorkItem
    MFShutdown
    MFStartup
    MFTEnumEx
'''.split():
    PACKS['mfplat', symbol] = 'media_foundation'

for symbol in '''
    MFCreateSinkWriterFromURL
    MFCreateSourceReaderFromMediaSource
    MFCreateSourceReaderFromURL
'''.split():
    PACKS['mfreadwrite', symbol] = 'media_foundation'

for symbol in '''
    ?dvpBegin@@YA?AW4DVPStatus@@XZ
    ?dvpBindToD3D11Device@@YA?AW4DVPStatus@@_KPEAUID3D11Device@@@Z
    ?dvpBindToD3D12Device@@YA?AW4DVPStatus@@_KPEAUID3D12Device@@@Z
    ?dvpBindToVkDevice@@YA?AW4DVPStatus@@_KPEAUVkDevice_T@@@Z
    ?dvpCloseD3D11Device@@YA?AW4DVPStatus@@PEAUID3D11Device@@@Z
    ?dvpCloseD3D12Device@@YA?AW4DVPStatus@@PEAUID3D12Device@@@Z
    ?dvpCloseVkDevice@@YA?AW4DVPStatus@@PEAUVkDevice_T@@@Z
    ?dvpCreateBuffer@@YA?AW4DVPStatus@@PEAUDVPSysmemBufferDescRec@@PEA_K@Z
    ?dvpCreateGPUD3D11Resource@@YA?AW4DVPStatus@@PEAUID3D11Resource@@PEA_K@Z
    ?dvpCreateGPUExternalResourceD3D12Device@@YA?AW4DVPStatus@@PEAUID3D12Device@@PEAUDVPGpuExternaResourceDescRec@@PEA_K@Z
    ?dvpCreateGPUExternalResourceVkDevice@@YA?AW4DVPStatus@@PEAUVkDevice_T@@PEAUDVPGpuExternaResourceDescRec@@PEA_K@Z
    ?dvpDestroyBuffer@@YA?AW4DVPStatus@@_K@Z
    ?dvpEnd@@YA?AW4DVPStatus@@XZ
    ?dvpFreeBuffer@@YA?AW4DVPStatus@@_K@Z
    ?dvpFreeSyncObject@@YA?AW4DVPStatus@@_K@Z
    ?dvpGetRequiredConstantsD3D11Device@@YA?AW4DVPStatus@@PEAI00000PEAUID3D11Device@@@Z
    ?dvpGetRequiredConstantsD3D12Device@@YA?AW4DVPStatus@@PEAI00000PEAUID3D12Device@@@Z
    ?dvpGetRequiredConstantsVkDevice@@YA?AW4DVPStatus@@PEAI00000PEAUVkDevice_T@@@Z
    ?dvpImportSyncObject@@YA?AW4DVPStatus@@PEAUDVPSyncObjectDescRec@@PEA_K@Z
    ?dvpInitD3D11Device@@YA?AW4DVPStatus@@PEAUID3D11Device@@I@Z
    ?dvpInitD3D12Device@@YA?AW4DVPStatus@@PEAUID3D12Device@@I@Z
    ?dvpInitVkDevice@@YA?AW4DVPStatus@@PEAUVkDevice_T@@IPEAX@Z
    ?dvpMapBufferEndAPI@@YA?AW4DVPStatus@@_K@Z
    ?dvpMapBufferEndD3D12@@YA?AW4DVPStatus@@_KPEAUID3D12CommandQueue@@@Z
    ?dvpMapBufferEndDVP@@YA?AW4DVPStatus@@_K@Z
    ?dvpMapBufferEndVk@@YA?AW4DVPStatus@@_KPEAUVkQueue_T@@@Z
    ?dvpMapBufferWaitAPI@@YA?AW4DVPStatus@@_K@Z
    ?dvpMapBufferWaitD3D12@@YA?AW4DVPStatus@@_KPEAUID3D12CommandQueue@@@Z
    ?dvpMapBufferWaitDVP@@YA?AW4DVPStatus@@_K@Z
    ?dvpMapBufferWaitVk@@YA?AW4DVPStatus@@_KPEAUVkQueue_T@@@Z
    ?dvpMemcpy2D@@YA?AW4DVPStatus@@_K0I000IIIII@Z
    ?dvpSyncObjClientWaitPartial@@YA?AW4DVPStatus@@_KI0@Z
    ?dvpUnbindFromD3D11Device@@YA?AW4DVPStatus@@_KPEAUID3D11Device@@@Z
    ?dvpUnbindFromD3D12Device@@YA?AW4DVPStatus@@_KPEAUID3D12Device@@@Z
    ?dvpUnbindFromVkDevice@@YA?AW4DVPStatus@@_KPEAUVkDevice_T@@@Z
'''.split():
    PACKS['dvp', symbol] = 'video_io'

# System32 x64 export #1, Windows SDK 10.0.28000.0 DirectML.h.
PACKS['directml', 1] = 'directml'


def match(key, name, dx12):
    if key == 'eossdk-win64-shipping' and name in EXTRA_GETTERS:
        return 'eos_offline'
    pack = PACKS.get((key, name)) or SERVICES.get((key, name))
    if pack == 'directml' and not dx12:
        raise ValueError('DirectML requires a DX12 import context')
    return pack
