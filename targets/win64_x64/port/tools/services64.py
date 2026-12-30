"""Additional guest ABI contracts. Names are exact and ordinals stay integers."""
SERVICES = {
    'd3d12': {
        'd3d12': """
            D3D12GetDebugInterface D3D12CreateDevice D3D12CreateRootSignatureDeserializer D3D12SerializeRootSignature
            D3D12SerializeVersionedRootSignature D3D12CreateVersionedRootSignatureDeserializer
        """.split(),
        'dxcompiler': """
            DxcCreateInstance
        """.split(),
        'sl.interposer': """
            CreateDXGIFactory CreateDXGIFactory1 CreateDXGIFactory2 D3D12CreateDevice
            D3D12SerializeRootSignature D3D12SerializeVersionedRootSignature
        """.split(),
    },
    'input': {
        'xinput1_3': ['XInputGetKeystroke', 'XInputGetDSoundAudioDeviceGuids'],
        'xinput1_4': ['XInputGetKeystroke', 'XInputGetAudioDeviceIds'],
        'dinput8': """
            DirectInput8Create
        """.split(),
        'hid': """
            HidD_FreePreparsedData HidD_GetFeature HidD_GetManufacturerString HidD_GetPreparsedData
            HidD_GetProductString HidD_GetSerialNumberString HidD_SetFeature HidP_GetCaps
            HidP_GetValueCaps
        """.split(),
    },
    'offline': {
        'libcurl': """
            curl_easy_escape curl_easy_getinfo curl_free curl_global_init_mem curl_multi_add_handle
            curl_multi_cleanup curl_multi_info_read curl_multi_init curl_multi_perform
            curl_multi_remove_handle
        """.split(),
        'winhttp': """
            WinHttpAddRequestHeaders WinHttpCloseHandle WinHttpConnect WinHttpOpen WinHttpOpenRequest
            WinHttpQueryDataAvailable WinHttpQueryHeaders WinHttpReadData WinHttpReceiveResponse
            WinHttpSendRequest WinHttpSetOption WinHttpSetStatusCallback WinHttpSetTimeouts
            WinHttpWriteData
        """.split(),
        'wininet': """
            InternetGetConnectedState
        """.split(),
        'ws2_32': """
            WSARecv WSASend WSASendDisconnect WSASocketW getnameinfo inet_pton
        """.split(),
    },
    'platform': {
        'advapi32': """
            GetUserNameW
        """.split(),
        'api-ms-win-crt-filesystem-l1-1-0': """
            _access
        """.split(),
        'api-ms-win-crt-runtime-l1-1-0': """
            __sys_nerr _execute_onexit_table _seh_filter_dll
        """.split(),
        'api-ms-win-crt-string-l1-1-0': """
            strspn
        """.split(),
        'api-ms-win-shcore-scaling-l1-1-1': """
            GetScaleFactorForMonitor
        """.split(),
        'dbghelp': """
            EnumerateLoadedModules64 MiniDumpWriteDump StackWalk64 SymCleanup SymFunctionTableAccess64
            SymGetModuleBase64 SymRefreshModuleList
        """.split(),
        'gdi32': """
            SetBkMode SetTextColor
        """.split(),
        'kernel32': """
            CancelIoEx CopyFileA CreateDirectoryExW CreateFile2 CreateProcessA
            DisableThreadLibraryCalls ExpandEnvironmentStringsA FindFirstFileA FindNextFileA FlsAlloc
            FlsFree FlsGetValue FlsGetValue2 FlsSetValue GetComputerNameA GetComputerNameW GetDateFormatEx
            GetLocalTime GetLogicalProcessorInformationEx GetOverlappedResultEx
            GetPhysicallyInstalledSystemMemory GetProcessId GetSystemCpuSetInformation
            GetSystemDirectoryW GetTimeFormatEx GetUserDefaultLocaleName GlobalMemoryStatus
            HeapQueryInformation InitOnceExecuteOnce InitializeConditionVariable InterlockedFlushSList
            InterlockedPopEntrySList IsThreadAFiber K32EnumProcesses K32GetModuleBaseNameA LocalAlloc
            OpenFileMappingA ReplaceFileW SetCriticalSectionSpinCount SetCurrentDirectoryA
            SetCurrentDirectoryW SetThreadIdealProcessor SetThreadInformation SetThreadSelectedCpuSets
            SleepConditionVariableCS TerminateThread WaitForMultipleObjectsEx lstrcmpA lstrlenA
        """.split(),
        'kernelbase': """
            IdnToAscii IdnToNameprepUnicode IdnToUnicode IsNormalizedString NormalizeString
        """.split(),
        'ntdll': """
            NtQueryInformationProcess RtlGetDeviceFamilyInfoEnum RtlLookupFunctionEntry
            RtlPcToFileHeader RtlVirtualUnwind
        """.split(),
        'ole32': """
            CoCreateGuid CoTaskMemAlloc StringFromGUID2
        """.split(),
        'powrprof': """
            CallNtPowerInformation
        """.split(),
        'shell32': """
            SHCreateDirectoryExW SHFileOperationA SHGetFolderPathA
        """.split(),
        'shlwapi': """
            PathFileExistsA PathRemoveFileSpecA
        """.split(),
        'user32': """
            AdjustWindowRect CreateDialogParamA DefWindowProcA DialogBoxParamA
            DisableProcessWindowsGhosting DispatchMessageA GetClassNameA GetKeyboardLayoutNameA
            GetPointerInfo GetPointerType GetTopWindow GetWindow GetWindowLongPtrA GetWindowTextA
            GetWindowTextLengthA InvalidateRect IsProcessDPIAware LoadCursorA LoadImageA PeekMessageA
            PostMessageA RegisterClassA RegisterClipboardFormatA SendMessageA SetProcessDPIAware
            SetWindowLongPtrA SetWindowTextA ShowCursor UpdateWindow
        """.split(),
        'vcruntime140': """
            __std_type_info_destroy_list
        """.split(),
        'winmm': """
            timeGetDevCaps timeKillEvent timeSetEvent
        """.split(),
    },
    'vendor': {
        'amd_ags_x64': """
            agsDeInitialize agsDriverExtensionsDX12_CreateDevice agsDriverExtensionsDX12_DestroyDevice
            agsDriverExtensionsDX12_PopMarker agsDriverExtensionsDX12_PushMarker agsGetVersionNumber
            agsInitialize
        """.split(),
        'amd_fidelityfx_loader_dx12': """
            ffxConfigure ffxCreateContext ffxDestroyContext ffxDispatch ffxQuery
        """.split(),
        'gfsdk_aftermath_lib.x64': """
            GFSDK_Aftermath_DX12_CreateContextHandle GFSDK_Aftermath_DX12_Initialize
            GFSDK_Aftermath_DX12_RegisterResource GFSDK_Aftermath_DX12_UnregisterResource
            GFSDK_Aftermath_DisableGpuCrashDumps GFSDK_Aftermath_EnableGpuCrashDumps
            GFSDK_Aftermath_GetCrashDumpStatus GFSDK_Aftermath_GetData GFSDK_Aftermath_GetDeviceStatus
            GFSDK_Aftermath_GetPageFaultInformation GFSDK_Aftermath_GetShaderDebugInfoIdentifier
            GFSDK_Aftermath_GpuCrashDump_CreateDecoder GFSDK_Aftermath_GpuCrashDump_DestroyDecoder
            GFSDK_Aftermath_GpuCrashDump_GenerateJSON GFSDK_Aftermath_GpuCrashDump_GetJSON
            GFSDK_Aftermath_ReleaseContextHandle GFSDK_Aftermath_SetEventMarker
        """.split(),
        'gfsdk_ssao_d3d12.win64': """
            GFSDK_SSAO_CreateContext_D3D12
        """.split(),
        'libxell': """
            xellAddMarkerData xellD3D12CreateContext xellDestroyContext xellGetVersion xellSetSleepMode
            xellSleep xellGetSleepMode xellSetLoggingCallback
        """.split(),
        'libxess': """
            xessD3D12CreateContext xessD3D12Execute xessD3D12Init xessDestroyContext
            xessGetInputResolution xessGetVersion xessSetVelocityScale
        """.split(),
        'libxess_fg': """
            xefgSwapChainD3D12InitFromSwapChainDesc xefgSwapChainGetProperties
            xefgSwapChainSetLoggingCallback xefgSwapChainD3D12CreateContext xefgSwapChainD3D12GetSwapChainPtr
            xefgSwapChainD3D12InitFromSwapChain xefgSwapChainD3D12TagFrameResource xefgSwapChainDestroy
            xefgSwapChainGetLastPresentStatus xefgSwapChainGetVersion xefgSwapChainSetEnabled
            xefgSwapChainSetLatencyReduction xefgSwapChainSetPresentId xefgSwapChainTagFrameConstants
        """.split(),
        'redgalaxy64': """
            ?CloudStorage@api@redgalaxy@@YAPEAVICloudStorage@12@XZ
            ?Friends@api@redgalaxy@@YAPEAVIFriends@12@XZ ?GetError@api@redgalaxy@@YAPEBVIError@12@XZ
            ?Init@api@redgalaxy@@YAXAEBUInitOptions@12@@Z
            ?ListenerRegistrar@api@redgalaxy@@YAPEAVIListenerRegistrar@12@XZ
            ?ProcessData@api@redgalaxy@@YAXXZ ?Shutdown@api@redgalaxy@@YAXXZ
            ?Telemetry@api@redgalaxy@@YAPEAVITelemetry@12@XZ ?User@api@redgalaxy@@YAPEAVIUser@12@XZ
            ?Utils@api@redgalaxy@@YAPEAVIUtils@12@XZ
        """.split(),
        'sl.interposer': """
            slEvaluateFeature slGetFeatureFunction slGetNewFrameToken slInit slIsFeatureLoaded
            slIsFeatureSupported slSetConstants slSetD3DDevice slSetFeatureLoaded slSetTagForFrame
            slShutdown slUpgradeInterface
        """.split(),
    },
    'xaudio2': {
        'dsound': [11],
        'xaudio2_9redist': [1],
    },
}
