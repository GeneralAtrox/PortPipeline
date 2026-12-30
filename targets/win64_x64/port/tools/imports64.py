"""Explicit import surface. Unknown names and ordinals fail generation."""
SYMBOLS = {
    "dbghelp": """
        SymFromAddr SymGetLineFromAddr64 SymInitialize SymSetOptions
    """.split(),
    "libcurl-x64": [1, 4, 6, 12, 16, 19, 29, 30],
    "libflac-8": """
        FLAC__stream_decoder_delete FLAC__stream_decoder_finish FLAC__stream_decoder_get_state
        FLAC__stream_decoder_init_stream FLAC__stream_decoder_new
        FLAC__stream_decoder_process_single FLAC__stream_decoder_process_until_end_of_metadata
        FLAC__stream_decoder_seek_absolute
    """.split(),
    "libmpg123-0": """
        mpg123_close mpg123_delete mpg123_exit mpg123_format mpg123_format_none
        mpg123_format_support mpg123_getformat mpg123_init mpg123_new mpg123_open_handle mpg123_read
        mpg123_replace_reader_handle mpg123_seek
    """.split(),
    "libopusfile-0": """
        op_free op_head op_open_callbacks op_pcm_seek op_read op_seekable
    """.split(),
    "libvorbisfile-3": """
        ov_clear ov_info ov_open_callbacks ov_read ov_seekable ov_streams ov_time_seek
    """.split(),
    "libxmp": """
        xmp_create_context xmp_end_player xmp_free_context xmp_load_module_from_callbacks
        xmp_play_buffer xmp_release_module xmp_seek_time xmp_set_player xmp_set_position
        xmp_start_player
    """.split(),
    "ole32": """
        CoInitializeEx CoTaskMemFree CoUninitialize
    """.split(),
    "sdl3": """
        SDL_AddGamepadMappingsFromFile SDL_BroadcastCondition SDL_CloseGamepad SDL_CloseIO
        SDL_CreateCondition SDL_CreateMutex SDL_CreateProperties SDL_CreateSemaphore
        SDL_CreateSystemCursor SDL_CreateThreadRuntime SDL_CreateWindow SDL_Delay
        SDL_DestroyAudioStream SDL_DestroyCondition SDL_DestroyCursor SDL_DestroyMutex
        SDL_DestroyProperties SDL_DestroyWindow SDL_DetachThread SDL_GamepadHasSensor
        SDL_GetAtomicInt SDL_GetAudioDeviceName SDL_GetAudioStreamDevice SDL_GetBooleanProperty
        SDL_GetCurrentAudioDriver SDL_GetCurrentDisplayMode SDL_GetCurrentVideoDriver
        SDL_GetDesktopDisplayMode SDL_GetDisplayForWindow SDL_GetError SDL_GetEventFilter
        SDL_GetFullscreenDisplayModes SDL_GetGamepadAxis SDL_GetGamepadButton SDL_GetGamepadJoystick
        SDL_GetGamepadNameForID SDL_GetGamepadProperties SDL_GetIOSize SDL_GetJoystickID
        SDL_GetJoysticks SDL_GetKeyName SDL_GetMouseState SDL_GetNumLogicalCPUCores
        SDL_GetPerformanceCounter SDL_GetPerformanceFrequency SDL_GetPointerProperty SDL_GetPrefPath
        SDL_GetPreferredLocales SDL_GetPrimaryDisplay SDL_GetScancodeName SDL_GetVersion
        SDL_GetWindowFlags SDL_GetWindowFullscreenMode SDL_GetWindowPixelFormat
        SDL_GetWindowProperties SDL_GetWindowSize SDL_GetWindowSizeInPixels SDL_HasSSE SDL_HasSSE2
        SDL_IOFromFile SDL_Init SDL_InitSubSystem SDL_IsGamepad SDL_LoadFunction SDL_LoadObject
        SDL_LockAudioStream SDL_LockMutex SDL_OpenAudioDeviceStream SDL_OpenGamepad
        SDL_PauseAudioStreamDevice SDL_PollEvent SDL_PumpEvents SDL_PutAudioStreamData SDL_Quit
        SDL_QuitSubSystem SDL_RaiseWindow SDL_ReadIO SDL_ResumeAudioStreamDevice SDL_RumbleGamepad
        SDL_RunApp SDL_SeekIO SDL_SetAtomicInt SDL_SetClipboardText SDL_SetCursor SDL_SetEventFilter
        SDL_SetGamepadSensorEnabled SDL_SetStringProperty SDL_SetWindowBordered
        SDL_SetWindowFullscreen SDL_SetWindowFullscreenMode SDL_SetWindowPosition
        SDL_SetWindowRelativeMouseMode SDL_SetWindowSize SDL_ShowFileDialogWithProperties
        SDL_ShowMessageBox SDL_ShowSimpleMessageBox SDL_ShowWindow SDL_SignalCondition
        SDL_SignalSemaphore SDL_StartTextInput SDL_StopTextInput SDL_SyncWindow SDL_TryWaitSemaphore
        SDL_UnloadObject SDL_UnlockAudioStream SDL_UnlockMutex SDL_Vulkan_CreateSurface
        SDL_Vulkan_GetInstanceExtensions SDL_Vulkan_GetVkGetInstanceProcAddr SDL_Vulkan_LoadLibrary
        SDL_WaitCondition SDL_WaitConditionTimeout SDL_WaitSemaphore SDL_WaitThread SDL_free
    """.split(),
    "vulkan-1": """
        vkAllocateCommandBuffers vkAllocateDescriptorSets vkAllocateMemory vkBeginCommandBuffer
        vkBindBufferMemory vkBindImageMemory vkCmdBeginRenderPass vkCmdBindDescriptorSets
        vkCmdBindIndexBuffer vkCmdBindVertexBuffers vkCmdBlitImage vkCmdClearColorImage
        vkCmdCopyBuffer vkCmdCopyBufferToImage vkCmdCopyImageToBuffer vkCmdDispatch vkCmdDraw
        vkCmdDrawIndexed vkCmdEndRenderPass vkCmdExecuteCommands vkCmdNextSubpass
        vkCmdPipelineBarrier vkCmdResetQueryPool vkCmdSetDepthBias vkCmdSetScissor vkCmdSetViewport
        vkCmdWriteTimestamp vkCreateBuffer vkCreateBufferView vkCreateCommandPool
        vkCreateComputePipelines vkCreateDescriptorPool vkCreateDescriptorSetLayout vkCreateDevice
        vkCreateFence vkCreateFramebuffer vkCreateGraphicsPipelines vkCreateImage vkCreateImageView
        vkCreateInstance vkCreatePipelineLayout vkCreateQueryPool vkCreateRenderPass vkCreateSampler
        vkCreateSemaphore vkCreateShaderModule vkDestroyBuffer vkDestroyDescriptorPool
        vkDestroyFramebuffer vkDestroyImage vkDestroyImageView vkDestroyPipeline vkDestroyRenderPass
        vkDestroySampler vkDestroySemaphore vkDestroyShaderModule vkDeviceWaitIdle
        vkEndCommandBuffer vkEnumerateDeviceExtensionProperties
        vkEnumerateInstanceExtensionProperties vkEnumeratePhysicalDevices vkFlushMappedMemoryRanges
        vkFreeDescriptorSets vkFreeMemory vkGetBufferMemoryRequirements vkGetDeviceQueue
        vkGetImageMemoryRequirements vkGetPhysicalDeviceFeatures vkGetPhysicalDeviceFormatProperties
        vkGetPhysicalDeviceImageFormatProperties vkGetPhysicalDeviceMemoryProperties
        vkGetPhysicalDeviceProperties vkGetPhysicalDeviceQueueFamilyProperties vkGetQueryPoolResults
        vkInvalidateMappedMemoryRanges vkMapMemory vkQueueSubmit vkResetFences vkUnmapMemory
        vkUpdateDescriptorSets vkWaitForFences
    """.split(),
    "ws2_32": [2, 3, 6, 8, 9, 10, 11, 14, 15, 17, 20, 21, 23, 51, 52, 55, 56, 57, 111, 115, 116],
    "advapi32": """
        AdjustTokenPrivileges LookupPrivilegeValueA OpenProcessToken RegOpenKeyExW RegQueryValueExW
        RegCloseKey RegOpenKeyExA RegQueryValueExA RegCreateKeyExA RegCreateKeyExW
        RegSetValueExA RegSetValueExW RegEnumKeyExA RegEnumKeyExW
    """.split(),
    "libfluidsynth-3": """
        delete_fluid_player delete_fluid_settings delete_fluid_synth fluid_player_add_mem
        fluid_player_get_status fluid_player_play fluid_player_set_loop fluid_player_stop
        fluid_settings_setint fluid_settings_setnum fluid_settings_setstr fluid_synth_program_reset
        fluid_synth_set_gain fluid_synth_sfload fluid_synth_system_reset fluid_synth_write_s16
        new_fluid_player new_fluid_settings new_fluid_synth
    """.split(),
    "gdi32": """
        GetDeviceCaps
    """.split(),
    "kernel32": """
        AcquireSRWLockExclusive AllocConsole AttachConsole CheckRemoteDebuggerPresent
        CreateDirectoryW CreateToolhelp32Snapshot DebugBreak FreeConsole FreeLibrary
        GetConsoleScreenBufferInfo GetCurrentDirectoryA GetCurrentProcessId
        CreateIoCompletionPort GetQueuedCompletionStatus PostQueuedCompletionStatus
        GetLogicalProcessorInformation CreateWaitableTimerW SetWaitableTimer CancelWaitableTimer
        GetCurrentProcessorNumber GetCurrentThreadId GetEnvironmentVariableA GetFileAttributesW
        GetModuleFileNameW GetModuleHandleA GetModuleHandleExA GetNumberOfConsoleInputEvents
        GetProcessTimes GetStartupInfoW GetStdHandle GetSystemInfo GetSystemTimeAsFileTime
        GlobalLock GlobalSize GlobalUnlock InitializeSListHead InitializeSRWLock LoadLibraryA
        ReplaceFileA GetVolumeInformationA GetVolumeInformationW GetDiskFreeSpaceExA
        MoveFileExW OpenThread OutputDebugStringA Process32FirstW Process32NextW
        QueryPerformanceCounter QueryPerformanceFrequency ReadConsoleInputA ReleaseSRWLockExclusive
        RemoveDirectoryW RemoveDirectoryA RtlCaptureStackBackTrace SetThreadAffinityMask SwitchToThread TlsAlloc
        TlsFree TlsSetValue TryAcquireSRWLockExclusive VirtualAlloc VirtualFree WriteConsoleA
        WriteFile
        CloseHandle CreateEventA CreateFileMappingA CreateFileW CreateThread DeleteCriticalSection
        DeviceIoControl EnterCriticalSection FindClose FindFirstFileW FindNextFileW GetCommandLineW
        GetCurrentProcess GetFileInformationByHandle GetFullPathNameW GetLastError GetModuleHandleW
        GetProcAddress GetProcessHeap GetStartupInfoA GetVersionExA HeapAlloc HeapFree
        InitializeCriticalSection InitializeCriticalSectionAndSpinCount IsProcessorFeaturePresent
        LeaveCriticalSection LoadLibraryW LocalFree MapViewOfFile MultiByteToWideChar ReadFile
        ResetEvent SetEvent SetFilePointer SetThreadPriority SetUnhandledExceptionFilter Sleep
        TerminateProcess TlsGetValue UnmapViewOfFile VirtualProtect VirtualQuery WaitForSingleObject
        WideCharToMultiByte
    """.split(),
    "ucrt": """
        __current_exception __current_exception_context __intrinsic_setjmp _c_exit _fileno _fseeki64
        _ftelli64 _get_narrow_winmain_command_line _get_osfhandle _gmtime64 _initialize_onexit_table
        _localtime64 _putenv_s _register_onexit_function _register_thread_local_exe_atexit_callback
        _seh_filter_exe _set_fmode _wcsicmp _wcsnicmp acos asin atan atan2 atan2f bsearch ceil
        clearerr cos cosf exp ferror fgets floor floorf fmod fputs log longjmp memchr pow powf qsort
        round roundf setvbuf sin sinf sqrt strcpy strcspn strerror strftime strpbrk strtod strtol
        strtoll strtoul strtoull tan tanf terminate wcscpy_s
        atof atoi __p__environ _putenv _wgetenv getenv _wmkdir _wremove _wrename _wstat64i32
        _set_new_mode calloc free malloc realloc _configthreadlocale localeconv __setusermatherr
        sqrtf _ismbblead __C_specific_handler memcmp memcpy memmove strchr strrchr strstr __p___argc
        __p___argv __p__acmdln _assert _beginthreadex _cexit _configure_narrow_argv _crt_atexit
        _endthreadex _errno _exit _initialize_narrow_environment _set_app_type _initterm _initterm_e
        _set_invalid_parameter_handler abort exit signal __acrt_iob_func __p__commode __p__fmode
        __stdio_common_vfprintf __stdio_common_vfscanf __stdio_common_vsprintf
        __stdio_common_vsscanf _wfopen _write fclose feof fflush fgetc fputc fread fseek ftell
        fwrite putchar puts ungetc _strdup _stricmp _strnicmp isalpha isprint isspace isxdigit
        memset strcmp strlen strncmp strncpy tolower toupper wcslen _time64 rand rand_s srand
    """.split(),
    "libpng16-16": """
        png_create_info_struct png_create_write_struct png_destroy_write_struct png_init_io
        png_set_IHDR png_set_PLTE png_write_end png_write_info png_write_row
    """.split(),
    "libsamplerate-0": """
        src_simple
    """.split(),
    "sdl2": """
        SDL_BuildAudioCVT SDL_CondSignal SDL_CondWait SDL_ConvertAudio SDL_CreateCond
        SDL_CreateMutex SDL_CreateRGBSurface SDL_CreateRGBSurfaceFrom
        SDL_CreateRGBSurfaceWithFormatFrom SDL_CreateRenderer SDL_CreateTexture
        SDL_CreateTextureFromSurface SDL_CreateThread SDL_CreateWindow SDL_Delay SDL_DestroyCond
        SDL_DestroyMutex SDL_DestroyRenderer SDL_DestroyTexture SDL_DestroyWindow SDL_FillRect
        SDL_FreeSurface SDL_GameControllerClose SDL_GameControllerEventState
        SDL_GameControllerGetAxis SDL_GameControllerGetButton SDL_GameControllerName
        SDL_GameControllerOpen SDL_GameControllerTypeForIndex SDL_GetCurrentDisplayMode
        SDL_GetDisplayBounds SDL_GetError SDL_GetKeyFromScancode SDL_GetKeyName SDL_GetModState
        SDL_GetMouseState SDL_GetNumVideoDisplays SDL_GetPrefPath SDL_GetRelativeMouseState
        SDL_GetRendererInfo SDL_GetRendererOutputSize SDL_GetTicks SDL_GetVersion
        SDL_GetWindowDisplayIndex SDL_GetWindowFlags SDL_GetWindowID SDL_GetWindowSize
        SDL_GetWindowSurface SDL_Init SDL_InitSubSystem SDL_IsGameController SDL_IsTextInputActive
        SDL_JoystickClose SDL_JoystickEventState SDL_JoystickGetAxis SDL_JoystickGetButton
        SDL_JoystickGetDeviceGUID SDL_JoystickGetGUIDFromString SDL_JoystickGetGUIDString
        SDL_JoystickGetHat SDL_JoystickName SDL_JoystickNumAxes SDL_JoystickNumHats SDL_JoystickOpen
        SDL_LockMutex SDL_LockSurface SDL_LockTexture SDL_LowerBlit SDL_MixAudioFormat
        SDL_NumJoysticks SDL_PauseAudio SDL_PeepEvents SDL_PollEvent SDL_PumpEvents SDL_Quit
        SDL_QuitSubSystem SDL_RenderClear SDL_RenderCopy SDL_RenderPresent SDL_RenderSetIntegerScale
        SDL_RenderSetLogicalSize SDL_SetHint SDL_SetHintWithPriority SDL_SetMainReady
        SDL_SetPaletteColors SDL_SetRelativeMouseMode SDL_SetRenderDrawColor SDL_SetRenderTarget
        SDL_SetWindowFullscreen SDL_SetWindowIcon SDL_SetWindowMinimumSize SDL_SetWindowSize
        SDL_SetWindowTitle SDL_ShowSimpleMessageBox SDL_StartTextInput SDL_StopTextInput
        SDL_UnlockMutex SDL_UnlockSurface SDL_UnlockTexture SDL_UpdateWindowSurface
        SDL_UpdateWindowSurfaceRects SDL_UpperBlit SDL_WaitEvent SDL_WaitThread
        SDL_WarpMouseInWindow SDL_free SDL_iconv_string SDL_memcpy SDL_qsort SDL_strlen SDL_wcslen
    """.split(),
    "sdl2_mixer": """
        Mix_AllocateChannels Mix_CloseAudio Mix_FreeMusic Mix_HaltChannel Mix_HaltMusic
        Mix_HookMusic Mix_Init Mix_LoadMUS Mix_OpenAudioDevice Mix_PauseMusic Mix_PlayChannel
        Mix_PlayMusic Mix_Playing Mix_PlayingMusic Mix_QuerySpec Mix_RegisterEffect Mix_ResumeMusic
        Mix_SetMusicCMD Mix_SetPanning Mix_VolumeMusic
    """.split(),
    "sdl2_net": """
        SDLNet_AllocPacket SDLNet_GetError SDLNet_Init SDLNet_ResolveHost SDLNet_UDP_Open
        SDLNet_UDP_Recv SDLNet_UDP_Send
    """.split(),
    "shell32": """
        SHGetKnownFolderPath SHOpenFolderAndSelectItems SHParseDisplayName
        CommandLineToArgvW ShellExecuteA
    """.split(),
    "shlwapi": """
        PathIsRelativeW
    """.split(),
    "user32": """
        CloseClipboard DestroyIcon GetClipboardData LoadIconA MessageBoxA MonitorFromWindow
        OpenClipboard SetClassLongPtrA ToAscii VkKeyScanA
        GetDC ReleaseDC
    """.split(),
    "winmm": """
        timeBeginPeriod
        midiOutGetDevCapsA midiOutGetErrorTextW midiOutGetNumDevs midiOutPrepareHeader
        midiOutUnprepareHeader midiStreamClose midiStreamOpen midiStreamOut midiStreamProperty
        midiStreamRestart midiStreamStop
    """.split(),
}

import crucible64
import optin64
import devices64
from ucrt64 import UCRT
import apisets64
from contracts64 import IMPORTS
from services64 import SERVICES
from extra64 import EXTRA
SERVICES['xaudio2']['xaudio2_9'] = ['XAudio2Create']
SERVICES['xaudio2']['xaudio2_9redist'].append('XAudio2Create')
SERVICES['xaudio2']['dsound'].extend([2, 'DirectSoundEnumerateA', 'DirectSoundCreate8'])
SERVICES['platform']['kernel32'].extend([
    'GetActiveProcessorGroupCount', 'GetActiveProcessorCount', 'SetThreadGroupAffinity', 'GetThreadGroupAffinity',
    'GetSystemDefaultLocaleName', 'FindFirstFileExA'])
for library, symbols in EXTRA.items():
    SYMBOLS.setdefault(library, []).extend(symbols)

PACKS = {
    'opengl': 'opengl32 libopenglrecorder', 'audio': 'avrt',
    'core': 'rpcrt4 hid setupapi kernel32 ucrt advapi32 shell32 shlwapi dbghelp ole32',
    'sdl3': 'sdl3', 'vulkan': 'vulkan-1',
    'codecs': 'libvorbisfile-3 libopusfile-0 libflac-8 libmpg123-0 libxmp',
    'sdl2': 'sdl2 sdl2_mixer libsamplerate-0 libpng16-16 libfluidsynth-3',
    'net': 'dnsapi iphlpapi wsock32 libcurl sdl2_net ws2_32 libcurl-x64', 'gdi': 'gdi32 user32', 'winmm': 'winmm',
}

# Additional units are selected by contract, even within an enabled pack.
# The original DLL and ordinal remain in port.json.
ORDINALS = {('shell32', 165): 'SHCreateDirectory', ('shlwapi', 219): 'QISearch',
            ('d3d12', 102): 'D3D12GetDebugInterface'}
ORDINALS.update({('oleaut32', n): name for n, name in crucible64.AUTOMATION.items()})
ORDINALS.update(devices64.ORDINALS)
ORDINALS["dsound", 9] = "GetDeviceID"
UNITS = {**crucible64.UNITS, **devices64.UNITS, **apisets64.UNITS}
for symbol in '''
    RtlDeleteFunctionTable RtlInstallFunctionTableCallback'''.split():
    UNITS['kernel32', symbol] = 'core', 'exception'
for symbol in '''
    RegConnectRegistryW RegCreateKeyW RegDeleteKeyExW RegDeleteKeyW RegDeleteValueA
    RegDeleteValueW RegEnumValueW RegFlushKey RegGetValueW RegLoadKeyW RegQueryInfoKeyW
    RegSaveKeyW'''.split():
    UNITS['advapi32', symbol] = 'core', 'registry'
UNITS['shlwapi', 'SHDeleteKeyW'] = 'core', 'registry'
for symbol in 'WaitOnAddress WakeByAddressAll WakeByAddressSingle'.split():
    UNITS['api-ms-win-core-synch-l1-2-0', symbol] = 'core', 'threads'
for symbol in '''
    __uncaught_exception __uncaught_exceptions __processing_throw __AdjustPointer
    __RTCastToVoid _CxxThrowException __CxxFrameHandler3 __RTDynamicCast __RTtypeid __std_exception_copy
    __std_exception_destroy __std_terminate __std_type_info_compare __std_type_info_name
    _purecall _set_purecall_handler wcschr wcsrchr wcsstr'''.split():
    UNITS['vcruntime140', symbol] = 'eh', 'vcruntime'
UNITS['vcruntime140_1', '__CxxFrameHandler4'] = 'eh', 'vcruntime'
for symbol in 'ConvertFiberToThread ConvertThreadToFiber CreateFiber DeleteFiber SwitchToFiber'.split():
    UNITS['kernel32', symbol] = 'platform', 'fibers'
for symbol in '''
    CreateThreadpoolTimer SetThreadpoolTimer WaitForThreadpoolTimerCallbacks CloseThreadpoolTimer
    CreateThreadpoolWait SetThreadpoolWait CloseThreadpoolWait
    ChangeTimerQueueTimer CreateEventExW CreateSemaphoreExW CreateTimerQueue
    CreateTimerQueueTimer CreateWaitableTimerA CreateWaitableTimerExW
    DeleteProcThreadAttributeList DeleteTimerQueueTimer FlushProcessWriteBuffers
    GetCurrentProcessorNumberEx GetNumaHighestNodeNumber GetNumaNodeProcessorMask
    GetNumaNodeProcessorMaskEx GetNumaProcessorNode GetNumaProcessorNodeEx GetPriorityClass
    GetSystemTimes GetThreadId GetThreadIdealProcessorEx GetThreadTimes
    InitializeProcThreadAttributeList IsProcessInJob OpenEventA OpenEventW OpenMutexW
    OpenSemaphoreW QueryDepthSList QueryInformationJobObject QueryUnbiasedInterruptTime
    QueueUserAPC RegisterWaitForSingleObject SetPriorityClass SetThreadErrorMode
    SetThreadStackGuarantee SetWaitableTimerEx SignalObjectAndWait UnregisterWait
    UnregisterWaitEx UpdateProcThreadAttribute'''.split():
    UNITS['kernel32', symbol] = 'platform', 'scheduling'
for symbol in 'GetDpiForMonitor GetProcessDpiAwareness SetProcessDpiAwareness'.split():
    UNITS['api-ms-win-shcore-scaling-l1-1-1', symbol] = 'ui', 'display_config'
for symbol in '''
    DwmFlush DwmGetCompositionTimingInfo DwmGetWindowAttribute DwmIsCompositionEnabled
    DwmSetWindowAttribute'''.split():
    UNITS['dwmapi', symbol] = 'ui', 'display_config'
for symbol in '''
    AdjustWindowRectExForDpi AllowSetForegroundWindow ChangeDisplaySettingsW
    DisplayConfigGetDeviceInfo EnumChildWindows FindWindowA GetActiveWindow GetAncestor
    GetCapture GetClassLongPtrW GetDisplayConfigBufferSizes GetParent GetProcessWindowStation
    GetThreadDesktop GetUserObjectInformationA GetUserObjectInformationW
    GetWindowDisplayAffinity GetWindowInfo GetWindowLongA IsChild IsWindowEnabled
    IsWindowVisible MapWindowPoints MonitorFromRect MoveWindow MsgWaitForMultipleObjectsEx
    PostThreadMessageA QueryDisplayConfig RedrawWindow SendMessageTimeoutA SendMessageTimeoutW
    SetWindowDisplayAffinity SetWindowLongA SetWindowPlacement WaitForInputIdle WindowFromPoint
    wsprintfA wsprintfW wvsprintfA'''.split():
    UNITS['user32', symbol] = 'ui', 'display_config'
for symbol in '''
    PathCchCombineEx PathCchSkipRoot'''.split():
    UNITS['api-ms-win-core-path-l1-1-0', symbol] = 'winapi', 'paths'
for symbol in '''
    ConnectNamedPipe CreateNamedPipeW GetNamedPipeHandleStateW TransactNamedPipe WaitNamedPipeW'''.split():
    UNITS['kernel32', symbol] = 'winapi', 'pipes'
for symbol in '''
    CancelSynchronousIo CopyFile2 CreateHardLinkW DeleteVolumeMountPointW FindFirstVolumeW
    FindNextVolumeW FindVolumeClose GetDriveTypeA GetLogicalDriveStringsW GetLongPathNameW
    GetPrivateProfileIntW GetPrivateProfileStringW GetTempFileNameA GetTempFileNameW
    GetVolumePathNameW GetVolumePathNamesForVolumeNameW GetWindowsDirectoryW MoveFileW
    NeedCurrentDirectoryForExePathW OpenFileMappingW ReOpenFile SetFileTime
    WritePrivateProfileStringW'''.split():
    UNITS['kernel32', symbol] = 'winapi', 'paths'
for symbol in '''
    SHCreateDirectory SHFileOperationW ShellExecuteExA ShellExecuteExW'''.split():
    UNITS['shell32', symbol] = 'winapi', 'paths'
for symbol in '''
    QISearch AssocQueryStringW PathAppendW PathCanonicalizeW PathFileExistsW
    PathRemoveFileSpecW'''.split():
    UNITS['shlwapi', symbol] = 'winapi', 'paths'
for symbol in '''
    ActivateActCtx AddDllDirectory CreateActCtxW FindResourceW GetDllDirectoryW GetVersion
    K32EnumProcessModulesEx K32GetModuleBaseNameW K32GetModuleFileNameExW LoadLibraryExA
    LoadResource LockResource PssCaptureSnapshot PssFreeSnapshot PssQuerySnapshot
    QueryFullProcessImageNameW RemoveDllDirectory SetDllDirectoryW SizeofResource'''.split():
    UNITS['kernel32', symbol] = 'winapi', 'pe_resources'
for symbol in '''
    EnumProcessModules EnumProcesses GetModuleBaseNameW GetModuleFileNameExW
    GetModuleInformation'''.split():
    UNITS['psapi', symbol] = 'winapi', 'pe_resources'
for symbol in '''
    GetFileVersionInfoSizeW GetFileVersionInfoW VerQueryValueW'''.split():
    UNITS['version', symbol] = 'winapi', 'pe_resources'

def entry(slot):
    dll = slot['dll'].lower().removesuffix('.dll')
    if optin64.PACKS.get((dll, slot['name'])) == 'diagnostics':
        return 'profiling'
    return UNITS.get((dll, service_symbol(dll, slot['name'])), (None, slot['pack']))[1]

def service_symbol(dll, name):
    name = ORDINALS.get((dll.lower().removesuffix('.dll'), name), name)
    if dll.lower().removesuffix('.dll') == 'user32' and name in (
            'EnumDisplaySettingsExA', 'EnumDisplaySettingsExW'):
        return 'EnumDisplaySettings'+name[-1]
    if name == 101 and dll.lower().removesuffix('.dll') == 'd3d12':
        return 'D3D12CreateDevice'
    if dll.lower().removesuffix('.dll') == 'xinput1_4':
        return {2:'XInputGetState', 3:'XInputSetState', 4:'XInputGetCapabilities',
                5:'XInputEnable', 7:'XInputGetBatteryInformation'}.get(name, name)
    return name

def uses_dx12(imports):
    return any(d.lower().removesuffix('.dll') in ('sl.interposer', 'd3d12')
               and service_symbol(d, n) == 'D3D12CreateDevice' for d,n in imports)

def resolve(dll, name, gl=False, dx12=False, *, guests=None):
    if guests and dll.lower() in guests:
        from guest64 import follow
        dll,name,_ = follow(guests,dll,name)
        if dll.lower() in guests:
            return 'guest'
    key = dll.lower().removesuffix('.dll')
    if pack := optin64.match(key, name, dx12):
        return pack
    if key == 'xinput1_3' and name in (2, 3):
        return 'input'
    name = service_symbol(dll, name)
    if (key, name) in UCRT:
        return 'ucrt'
    if (key, name) in UNITS:
        return UNITS[key, name][0]
    # Stateful USER32 functions share the window state in core/windows64.c.
    if key == 'user32' and name in ('EnumDisplayMonitors', 'ClipCursor', 'GetClipCursor',
                                   'GetCursorPos', 'SetCursorPos', 'SetCursor', 'GetCursor'):
        return 'core'
    for pack, libraries in SERVICES.items():
        if name in libraries.get(key, ()):
            return pack
    if dx12 and key in IMPORTS and name in IMPORTS[key][1]:
        if key == 'dxgi':
            return 'd3d12'
        if key.startswith('xinput'):
            return 'input'
    if key in IMPORTS and name in IMPORTS[key][1]:
        return IMPORTS[key][0]
    if key.startswith('api-ms-win-crt-') or key in ('ucrtbase', 'msvcrt', 'vcruntime140'):
        key = 'ucrt'
    if name not in SYMBOLS.get(key, ()):
        raise ValueError(f'unresolved import {dll}!{name}')
    if (key == 'sdl2' and gl) or (key == 'gdi32' and name != 'GetDeviceCaps'):
        return 'opengl'
    if (key == 'winmm' and name.startswith('wave')) or (key == 'ole32' and name in EXTRA['ole32']):
        return 'audio'
    if key == 'winmm' and name in ('timeGetTime','timeEndPeriod'):
        return 'core'
    if key == 'user32' and name in EXTRA['user32']:
        return 'gdi'
    if (key == 'user32' and name not in ('GetDC', 'ReleaseDC')) or name == 'timeBeginPeriod':
        return 'core'
    return next(k for k, names in PACKS.items() if key in names.split())

apisets64.bind(UNITS, resolve)
