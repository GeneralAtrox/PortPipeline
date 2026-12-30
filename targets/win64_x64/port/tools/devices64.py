"""Exact Win64 contracts. Keep ordinal aliases separate from heuristic late lookups."""
ORDINALS = {
    ('dsound', 1): 'DirectSoundCreate',
    ('dsound', 3): 'DirectSoundEnumerateW',
    ('dsound', 6): 'DirectSoundCaptureCreate',
    ('dsound', 8): 'DirectSoundCaptureEnumerateW',
    ('dsound', 12): 'DirectSoundCaptureCreate8',
    ('ws2_32', 12): 'inet_ntoa',
    ('ws2_32', 22): 'shutdown',
    ('ws2_32', 53): 'getprotobyname',
    ('ws2_32', 103): 'WSAAsyncGetHostByName',
    ('ws2_32', 108): 'WSACancelAsyncRequest',
    ('xaudio2_9', 1): 'XAudio2Create',
    ('xinput1_3', 2): 'XInputGetState',
    ('xinput1_3', 3): 'XInputSetState',
}

UNITS = {}
for symbol in '''
    DirectSoundCaptureCreate DirectSoundCaptureCreate8 DirectSoundCaptureEnumerateW
    DirectSoundCreate DirectSoundEnumerateW'''.split():
    UNITS['dsound', symbol] = 'audio', 'effects'
for symbol in '''
    CreateFX'''.split():
    UNITS['xapofx1_5', symbol] = 'audio', 'effects'
for symbol in '''
    X3DAudioCalculate X3DAudioInitialize'''.split():
    UNITS['x3daudio1_7', symbol] = 'audio', 'spatial'
for symbol in '''
    D3D11On12CreateDevice'''.split():
    UNITS['d3d11', symbol] = 'd3d11', 'interop'
for symbol in '''
    DXGIGetDebugInterface1'''.split():
    UNITS['dxgi', symbol] = 'd3d12', 'debug_layer'
for symbol in '''
    D3DPERF_BeginEvent D3DPERF_EndEvent'''.split():
    UNITS['d3d9', symbol] = 'diagnostics', 'diagnostics'
for symbol in '''
    D3DDisassemble'''.split():
    UNITS['d3dcompiler_43', symbol] = 'diagnostics', 'diagnostics'
for symbol in '''
    HidD_FlushQueue HidD_GetIndexedString HidP_GetButtonCaps HidP_GetData HidP_MaxDataListLength
    HidP_SetUsageValue HidP_SetUsages'''.split():
    UNITS['hid', symbol] = 'input', 'peripherals'
for symbol in '''
    ImmAssociateContextEx ImmCreateContext ImmDestroyContext ImmGetConversionStatus
    ImmGetDescriptionW ImmGetIMEFileNameW ImmGetProperty ImmSetOpenStatus'''.split():
    UNITS['imm32', symbol] = 'input', 'peripherals'
for symbol in '''
    ActivateKeyboardLayout CloseTouchInputHandle DragDetect EnableMouseInPointer GetKeyNameTextW
    GetKeyboardLayoutList GetKeyboardLayoutNameW GetPointerPenInfo GetPointerTouchInfo
    GetRawInputDeviceInfoW GetTouchInputInfo IsMouseInPointerEnabled MapVirtualKeyExA
    RegisterHotKey RegisterTouchWindow SendInput UnregisterHotKey VkKeyScanExW'''.split():
    UNITS['user32', symbol] = 'input', 'peripherals'
for symbol in '''
    DnsQuery_A'''.split():
    UNITS['dnsapi', symbol] = 'net', 'address_ex'
for symbol in '''
    ConvertInterfaceGuidToLuid ConvertInterfaceLuidToIndex GetAdaptersInfo GetIfEntry
    GetIpForwardTable GetNetworkParams IcmpCloseHandle IcmpCreateFile IcmpSendEcho if_nametoindex'''.split():
    UNITS['iphlpapi', symbol] = 'net', 'address_ex'
for symbol in '''
    TransmitFile'''.split():
    UNITS['mswsock', symbol] = 'net', 'address_ex'
for symbol in '''
    IdnToAscii'''.split():
    UNITS['normaliz', symbol] = 'net', 'address_ex'
for symbol in '''
    WinHttpGetDefaultProxyConfiguration WinHttpGetIEProxyConfigForCurrentUser
    WinHttpGetProxyForUrl'''.split():
    UNITS['winhttp', symbol] = 'net', 'address_ex'
for symbol in '''
    FreeAddrInfoExW GetAddrInfoExCancel GetAddrInfoExW InetNtopW WSAStringToAddressA WSAStringToAddressW
    getprotobyname inet_ntoa inet_ntop'''.split():
    UNITS['ws2_32', symbol] = 'net', 'address_ex'
for symbol in '''
    WSAAsyncGetHostByName WSACancelAsyncRequest WSACloseEvent WSACreateEvent WSAEnumNetworkEvents
    WSAEventSelect WSAPoll WSAResetEvent WSASetEvent WSASocketA WSAWaitForMultipleEvents shutdown'''.split():
    UNITS['ws2_32', symbol] = 'net', 'socket_ex'
for symbol in '''
    SDL_GameControllerHasSensor SDL_GameControllerRumbleTriggers
    SDL_GameControllerSetSensorEnabled SDL_HapticDestroyEffect SDL_HapticNewEffect
    SDL_HapticNumEffects SDL_HapticNumEffectsPlaying SDL_HapticQuery SDL_HapticRunEffect
    SDL_HapticSetGain SDL_HapticStopEffect SDL_HapticUpdateEffect SDL_JoystickGetAttached
    SDL_JoystickGetBall SDL_JoystickGetDeviceInstanceID SDL_JoystickGetGUID SDL_JoystickGetProduct
    SDL_JoystickGetType SDL_JoystickGetVendor SDL_JoystickHasLED SDL_JoystickHasRumble
    SDL_JoystickHasRumbleTriggers SDL_JoystickIsHaptic SDL_JoystickNumBalls SDL_JoystickRumble
    SDL_JoystickSendEffect SDL_JoystickSetLED'''.split():
    UNITS['sdl2', symbol] = 'sdl2', 'joysticks'
for symbol in '''
    ImageNtHeader SymAddrIncludeInlineTrace SymFromInlineContext SymGetLineFromInlineContext
    SymGetModuleInfo64 SymGetModuleInfoW64 SymGetOptions SymGetSymFromAddr64 SymInitializeW
    SymLoadModuleExW SymQueryInlineTrace SymSetSearchPathW SymUnloadModule64'''.split():
    UNITS['dbghelp', symbol] = 'winapi', 'debug_info'
for symbol in '''
    CM_Get_Device_IDW SetupDiGetClassDevsExW SetupDiGetDevicePropertyW SetupDiOpenDevRegKey
    SetupGetInfDriverStoreLocationW'''.split():
    UNITS['setupapi', symbol] = 'winapi', 'debug_info'
for symbol in '''
    GetRestrictedErrorInfo RoSetErrorReportingFlags'''.split():
    UNITS['api-ms-win-core-winrt-error-l1-1-0', symbol] = 'winapi', 'winrt'
for symbol in '''
    RoActivateInstance RoGetActivationFactory RoInitialize RoUninitialize'''.split():
    UNITS['api-ms-win-core-winrt-l1-1-0', symbol] = 'winapi', 'winrt'
for symbol in '''
    RoGetBufferMarshaler'''.split():
    UNITS['api-ms-win-core-winrt-robuffer-l1-1-0', symbol] = 'winapi', 'winrt'
for symbol in '''
    WindowsCompareStringOrdinal WindowsCreateString WindowsCreateStringReference
    WindowsDeleteString WindowsDuplicateString WindowsGetStringRawBuffer'''.split():
    UNITS['api-ms-win-core-winrt-string-l1-1-0', symbol] = 'winapi', 'winrt'
for symbol in '''
    CoCreateFreeThreadedMarshaler CoGetApartmentType CoGetContextToken CoTaskMemRealloc
    IIDFromString PropVariantCopy RoGetAgileReference'''.split():
    UNITS['ole32', symbol] = 'winapi', 'winrt'
