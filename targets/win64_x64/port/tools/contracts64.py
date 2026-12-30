"""Additional explicit Win64 service contracts. No wildcard DLL forwarding."""
IMPORTS = {
    'ntdll': ('core', ['RtlGetVersion', 'RtlCaptureStackBackTrace', 'RtlUnwindEx', 'RtlVirtualUnwind', 'RtlLookupFunctionEntry']),
    'msvcrt': ('core', ['__mb_cur_max', '__dllonexit']),
    'advapi32': ('winapi', """
        CryptCreateHash CryptDestroyHash CryptDestroyKey CryptEncrypt CryptGetHashParam CryptHashData
        CryptImportKey GetUserNameA
    """.split()),
    'crypt32': ('winapi', """
        CertAddCertificateContextToStore CertCloseStore CertCreateCertificateChainEngine
        CertEnumCertificatesInStore CertFindCertificateInStore CertFindExtension
        CertFreeCertificateChain CertFreeCertificateChainEngine CertFreeCertificateContext
        CertGetCertificateChain CertGetNameStringA CertGetNameStringW CertOpenStore CryptDecodeObjectEx
        CryptQueryObject CryptStringToBinaryA CryptVerifyMessageSignature PFXImportCertStore
    """.split()),
    'dnsapi': ('net', """
        DnsQuery_UTF8
    """.split()),
    'gdi32': ('ui', """
        GetDeviceGammaRamp SetDeviceGammaRamp BitBlt CombineRgn CreateBitmap CreateCompatibleBitmap CreateCompatibleDC CreateDCW
        CreateDIBSection CreateFontIndirectW CreateRectRgn CreateSolidBrush DeleteDC DeleteObject
        GetDIBits GetICMProfileW GetStockObject GetTextExtentPoint32A GetTextMetricsW Rectangle
        SelectObject SetDCBrushColor SetPixel
    """.split()),
    'imm32': ('ui', """
        ImmAssociateContext ImmGetCandidateListW ImmGetCompositionFontW ImmGetCompositionStringW
        ImmGetContext ImmGetIMEFileNameA ImmNotifyIME ImmReleaseContext ImmSetCandidateWindow
        ImmSetCompositionStringW ImmSetCompositionWindow
    """.split()),
    'iphlpapi': ('net', """
        GetBestInterfaceEx GetIpAddrTable
    """.split()),
    'kernel32': ('winapi', """
        AcquireSRWLockShared CloseThreadpoolWork CompareStringA CompareStringEx CompareStringW
        CopyFileExW CopyFileW CreateConsoleScreenBuffer CreatePipe CreateProcessW CreateSymbolicLinkW
        CreateThreadpoolWork QueueUserWorkItem DecodePointer EncodePointer EnumResourceNamesW EnumSystemLocalesW
        ExitProcess ExitThread FileTimeToSystemTime FindCloseChangeNotification
        FindFirstChangeNotificationW FindFirstFileExW FindNextChangeNotification FreeEnvironmentStringsW
        FreeLibraryAndExitThread FreeLibraryWhenCallbackReturns GenerateConsoleCtrlEvent GetACP
        lstrcatW GetCPInfo GetCommandLineA GetConsoleMode GetConsoleOutputCP GetCurrentDirectoryW GetDateFormatW
        GetDiskFreeSpaceExW GetDriveTypeW GetEnvironmentStringsW GetExitCodeProcess GetExitCodeThread
        GetFileInformationByHandleEx GetFileTime GetFileType GetFinalPathNameByHandleW GetLocaleInfoEx
        GetLocaleInfoW GetLogicalDrives GetModuleFileNameA GetNativeSystemInfo GetOEMCP GetStringTypeW
        GetSystemDirectoryA GetSystemPowerStatus GetTickCount64 GetTimeFormatW GetUserDefaultLCID
        GlobalFree InitOnceBeginInitialize InitOnceComplete InitializeCriticalSectionEx
        InterlockedPushEntrySList IsValidCodePage IsValidLocale IsWow64Process K32EnumProcessModules
        K32GetModuleFileNameExA K32GetModuleInformation K32GetPerformanceInfo K32GetProcessMemoryInfo
        LCMapStringEx LCMapStringW LoadLibraryExW MulDiv PeekConsoleInputA PeekNamedPipe Process32First
        Process32Next ReadConsoleA ReadConsoleW ReadProcessMemory ReleaseSRWLockShared RtlPcToFileHeader
        RtlUnwind SetConsoleActiveScreenBuffer SetConsoleCtrlHandler SetConsoleMode SetConsoleOutputCP
        SetConsoleScreenBufferSize SetEnvironmentVariableA SetEnvironmentVariableW SetErrorMode
        SetFileAttributesW SetFileInformationByHandle SetHandleInformation SetNamedPipeHandleState
        SetStdHandle SetThreadExecutionState SleepConditionVariableSRW SleepEx SubmitThreadpoolWork
        WaitForThreadpoolWorkCallbacks
        SystemTimeToTzSpecificLocalTime Thread32First Thread32Next VerSetConditionMask
        VerifyVersionInfoA VerifyVersionInfoW WakeAllConditionVariable WakeConditionVariable
        WriteConsoleInputA WriteConsoleW
    """.split()),
    'oleaut32': ('winapi', [2, 6, 8, 9]),
    'setupapi': ('winapi', """
        CM_Get_Device_IDA CM_Get_Parent CM_Locate_DevNodeA SetupDiEnumDeviceInfo SetupDiGetClassDevsA
        SetupDiGetDeviceInstanceIdA SetupDiGetDeviceRegistryPropertyW
    """.split()),
    'shell32': ('winapi', """
        ExtractIconExW DragAcceptFiles DragFinish DragQueryFileW SHBrowseForFolderW SHGetFolderPathW
        SHGetPathFromIDListW ShellExecuteW Shell_NotifyIconW
    """.split() + [155, 190]),
    'shlwapi': ('winapi', [12]),
    'user32': ('ui', """
        GetClassNameW IsGUIThread IsRectEmpty
        AdjustWindowRectEx AttachThreadInput BeginPaint CallNextHookEx CallWindowProcW
        ChangeDisplaySettingsExW CheckMenuItem ClipCursor CreateIconFromResource
        CreateIconFromResourceEx CreateIconIndirect CreatePopupMenu CreateWindowExA DeleteMenu
        DestroyCursor DestroyMenu DestroyWindow DialogBoxIndirectParamW DrawTextW EnableMenuItem
        EnableWindow EndDialog EndPaint EnumClipboardFormats EnumDisplayDevicesA EnumDisplayDevicesW
        EnumDisplayMonitors EnumDisplaySettingsA EnumDisplaySettingsW EnumWindows FillRect FlashWindowEx
        GetAsyncKeyState GetClassInfoExW GetClientRect GetClipCursor GetClipboardFormatNameA
        GetClipboardSequenceNumber GetCursorPos GetDesktopWindow GetDlgItem GetDoubleClickTime GetFocus
        GetKeyState GetKeyboardLayout GetKeyboardState GetMenu GetMenuItemInfoW GetMessageA
        GetMessageExtraInfo GetMessagePos GetMessageTime GetMessageW GetMonitorInfoA GetMonitorInfoW
        GetPropW GetQueueStatus GetRawInputBuffer GetRawInputData GetRawInputDeviceInfoA
        GetRawInputDeviceList GetSystemMetrics GetUpdateRect GetWindowLongPtrW GetWindowLongW
        GetWindowPlacement GetWindowRect GetWindowTextLengthW GetWindowTextW GetWindowThreadProcessId
        InsertMenuW IntersectRect IsClipboardFormatAvailable IsIconic IsWindow IsZoomed KillTimer
        LoadCursorW LoadIconW MapVirtualKeyA MapVirtualKeyW MessageBoxW MonitorFromPoint
        MsgWaitForMultipleObjects PostMessageW PostThreadMessageW PtInRect RegisterClassExA
        RegisterClassW RegisterClipboardFormatW RegisterDeviceNotificationW RegisterRawInputDevices
        RegisterWindowMessageA RegisterWindowMessageW ReleaseCapture RemovePropW ScreenToClient
        SendMessageW SetActiveWindow SetCapture SetCursor SetCursorPos SetFocus SetForegroundWindow
        SetLayeredWindowAttributes SetMenuItemInfoW SetParent SetPropW SetRectEmpty SetTimer
        SetWindowLongPtrW SetWindowLongW SetWindowPos SetWindowRgn SetWindowTextW SetWindowsHookExW
        ShowWindow SystemParametersInfoA SystemParametersInfoW ToUnicode TrackMouseEvent TrackPopupMenu
        UnhookWindowsHookEx UnregisterClassA UnregisterClassW UnregisterDeviceNotification ValidateRect
    """.split()),
    'version': ('winapi', """
        GetFileVersionInfoA GetFileVersionInfoSizeA VerQueryValueA
    """.split()),
    'wintrust': ('winapi', """
        WinVerifyTrust
    """.split()),
    'wldap32': ('net', [22, 26, 27, 30, 32, 33, 35, 41, 45, 46, 50, 60, 79, 143, 200, 211, 217, 301]),
    'ws2_32': ('net', """
        WSAAddressToStringW WSAIoctl
    """.split() + [1, 4, 5, 7, 13, 16, 18, 19, 112, 151]),
    'gdiplus': ('ui', """
        GdipAlloc GdipBitmapLockBits GdipBitmapUnlockBits GdipCloneImage GdipCreateBitmapFromScan0
        GdipCreateBitmapFromStream GdipDisposeImage GdipFree GdipGetImageEncoders
        GdipGetImageEncodersSize GdipGetImageHeight GdipGetImageWidth GdipSaveImageToStream
        GdiplusShutdown GdiplusStartup
    """.split()),
    'imagehlp': ('winapi', """
        ImageEnumerateCertificates ImageGetCertificateData ImageGetCertificateHeader
    """.split()),
    'ole32': ('winapi', """
        CoInitializeSecurity CoSetProxyBlanket OleInitialize OleUninitialize RegisterDragDrop
        ReleaseStgMedium RevokeDragDrop
    """.split()),
}


DYNAMIC = {
    'd3dcompiler_47': ('d3d11', ['D3DCompile']),
    'd3d11': ('d3d11', ['D3D11CreateDevice', 'D3D11CreateDeviceAndSwapChain']),
    'dxgi': ('d3d11', ['CreateDXGIFactory', 'CreateDXGIFactory1', 'CreateDXGIFactory2']),
    **{n: ('ui', ['XInputGetCapabilities', 'XInputGetState', 'XInputSetState', 'XInputEnable',
                  'XInputGetBatteryInformation']) for n in ('xinput1_3','xinput1_4','xinput9_1_0')},
}
IMPORTS.update(DYNAMIC)
# Core and UI libraries also have static contracts. Do not replace those
# lists when tracking additional GetProcAddress candidates.
IMPORTS['bcrypt']=('core',['BCryptGenRandom'])
IMPORTS['user32'][1].append('GetDpiForWindow')
IMPORTS['kernel32'][1].extend('''WaitOnAddress WakeByAddressSingle WakeByAddressAll
    SetThreadDescription GetThreadDescription GetSystemTimePreciseAsFileTime TryAcquireSRWLockShared'''.split())
DYNAMIC.update({
    'api-ms-win-core-synch-l1-2-0': ('core', ['WaitOnAddress','WakeByAddressSingle','WakeByAddressAll']),
    'bcrypt': IMPORTS['bcrypt'],
    'advapi32': ('core',['SystemFunction036']),
    'user32': ('ui',['GetDpiForWindow']),
    'shell32': ('core',['SHGetKnownFolderPath']),
    'kernel32': ('core','''GetLogicalProcessorInformationEx FlsAlloc FlsFree FlsGetValue FlsGetValue2
        FlsSetValue InitOnceExecuteOnce InitializeConditionVariable SleepConditionVariableCS
        SleepConditionVariableSRW WakeConditionVariable WakeAllConditionVariable
        WaitOnAddress WakeByAddressSingle WakeByAddressAll SetThreadDescription GetThreadDescription
        GetSystemTimePreciseAsFileTime TryAcquireSRWLockShared CreateIoCompletionPort
        GetQueuedCompletionStatus PostQueuedCompletionStatus GetCurrentProcessorNumber
        InitializeCriticalSectionAndSpinCount GetTempPath2W
        GetSystemCpuSetInformation SetThreadSelectedCpuSets SetThreadGroupAffinity
        GetActiveProcessorGroupCount GetActiveProcessorCount
        GetLogicalProcessorInformation CreateWaitableTimerW SetWaitableTimer CancelWaitableTimer'''.split()),
})


# Optional desktop and multimedia probes. Resolve each through its regular
# import owner, including opt-in units, never via a native LoadLibrary.
PROBES = {
    'xinput1_4': 'XInputGetKeystroke XInputGetAudioDeviceIds',
    'xinput1_3': 'XInputGetKeystroke XInputGetDSoundAudioDeviceGuids',
    'shcore': 'GetDpiForMonitor SetProcessDpiAwareness',
    'psapi': 'GetModuleFileNameExW',
    'ntdll': 'RtlGetVersion',
    'user32': 'SetProcessDPIAware SetProcessDpiAwarenessContext EnableNonClientDpiScaling '
              'GetTouchInputInfo CloseTouchInputHandle RegisterTouchWindow',
    'kernel32': 'InitializeCriticalSectionEx CompareStringEx LCMapStringEx LocaleNameToLCID '
                'GetDateFormatEx GetTimeFormatEx AreFileApisANSI',
    'dsound': 'DirectSoundCreate8 DirectSoundEnumerateW DirectSoundCaptureCreate8 DirectSoundCaptureEnumerateW',
}
SLICES = '''AcquireSRWLockExclusive ReleaseSRWLockExclusive AcquireSRWLockShared ReleaseSRWLockShared
    TryAcquireSRWLockExclusive TryAcquireSRWLockShared GetFinalPathNameByHandleW SetThreadStackGuarantee
    SetThreadDescription SleepConditionVariableSRW WakeConditionVariable WakeAllConditionVariable'''.split()


def desktop_probes(block, libraries, probes):
    # Length-delimited strings may be adjacent in native string pools.
    # Require two exact adjacent names before accepting non-NUL evidence.
    lower = block.lower()
    pads = (b'xinput1_4.dll', b'xinput1_3.dll', b'xinput1_2.dll', b'xinput1_1.dll', b'xinput9_1_0.dll')
    for left,right in zip(pads,pads[1:]):
        if left+right in lower:
            libraries.update((left.decode(),right.decode()))
    slices = {s:s.encode() for s in SLICES if s.encode() in block}
    if any(b'kernel32'+needle in block for needle in slices.values()):
        libraries.add('kernel32')
    for symbol,needle in slices.items():
        for other,word in slices.items():
            if needle+word in block:
                probes.update((('kernel32',symbol),('kernel32',other)))
        if needle+b'\0' in block or b'kernel32'+needle in block:
            probes.add(('kernel32',symbol))
    # A caller that looks up one condition variable service needs all of them.
    # The last name in a pool can sit directly before pointer data.
    family = {('kernel32',s) for s in slices if 'ConditionVariable' in s}
    if not family.isdisjoint(probes):
        probes.update(family)
    for dll,names in PROBES.items():
        probes.update((dll,n) for n in names.split() if (n+'\0').encode() in block)


def lookups(modules, desktop=False):
    """Conservative evidence for late-bound APIs. Never treat strings as IAT slots."""
    from imports64 import uses_dx12, resolve
    from modules64 import follow
    from image64 import chunks
    effective = [follow(modules,d,n)[:2] for p in modules.values() for d,n,_ in p.imports+p.delay]
    dx12 = uses_dx12(effective)
    gl = any(n=='SDL_GL_GetProcAddress' for _,n in effective)
    found = set()
    for module,p in modules.items():
        # Preserve GetProcAddress on a forward-only facade even if no static
        # caller imports that particular alias. Never expose an arbitrary host DLL.
        for symbol,target in p.exports.items():
            if not isinstance(target,str):
                continue
            dll,name,_ = follow(modules,module,symbol)
            if dll in modules:
                continue
            try:
                pack = resolve(dll,name,gl,dx12)
            except ValueError:
                continue
            found.add((dll,name,pack))
        if not any(sym == 'GetProcAddress' for _,sym,_ in p.imports+p.delay):
            continue
        # Scan bounded overlapping windows, retaining only exact evidence.
        # SparseImage has neither a dense lower() nor an unbounded slice.
        libraries, symbols, probes = set(), set(), set()
        keys = DYNAMIC.keys() | PROBES.keys() if desktop else DYNAMIC.keys()
        dlls = [k+ext for k in keys for ext in ('.dll','')]
        literals = [(d,(d+'\0').encode(enc)) for d in dlls for enc in ('ascii','utf-16le')]
        names = {name:(name+'\0').encode() for _,ns in DYNAMIC.values() for name in ns}
        overlap = max(96, max(len(needle) for _,needle in literals+list(names.items())))
        for _,block in chunks(p,overlap):
            if desktop:
                desktop_probes(block, libraries, probes)
            lower = block.lower()
            libraries.update(d for d,needle in literals if d not in libraries and needle in lower)
            symbols.update(n for n,needle in names.items() if n not in symbols and needle in block)
        static = {(d.lower(),n) for d,n,_ in p.imports+p.delay}
        for key,n in probes:
            dll = key+'.dll'
            if (dll,n) not in static and dll not in modules and not libraries.isdisjoint((key,dll)):
                found.add((dll,n,resolve(dll,n,gl,dx12)))
        for key,(_,names) in DYNAMIC.items():
            if key=='d3dcompiler_47' and (dx12 or libraries.isdisjoint(('d3d11','d3d11.dll'))):
                continue
            dll = key+'.dll'
            aliases = (dll,key)
            if dll in modules or libraries.isdisjoint(aliases):
                continue
            for name in names:
                if name in symbols:
                    found.add((dll,name,resolve(dll,name,gl,dx12)))
    # Mixed D3D11/12 applications import D3D12 by ordinal, then request
    # the same exports through GetProcAddress. Expose only bound targets.
    if dx12 and any(d.lower()=='d3d11.dll' for d,n in effective):
        from imports64 import service_symbol
        for dll,symbol in effective:
            dll=dll.lower()
            if dll in modules or dll not in ('d3d11.dll','d3d12.dll','dxgi.dll'):
                continue
            name=service_symbol(dll,symbol)
            if name in ('D3D11CreateDevice','D3D11CreateDeviceAndSwapChain','D3D11On12CreateDevice',
                        'D3D12CreateDevice','D3D12GetDebugInterface','D3D12SerializeRootSignature',
                        'CreateDXGIFactory','CreateDXGIFactory1','CreateDXGIFactory2','DXGIGetDebugInterface1'):
                found.add((dll,name,resolve(dll,name,gl,dx12)))
    return [dict(dll=d,name=n,pack=k) for d,n,k in sorted(found,key=lambda x:(x[0],isinstance(x[1],str),x[1]))]
