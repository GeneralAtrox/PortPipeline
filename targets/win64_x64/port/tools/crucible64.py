"""Individual optional Win64 units selected from exact static or late imports."""

# System32 OLEAUT32 x64 and SDK OleAuto.h. Keep integer IAT identities.
AUTOMATION = {
    10: 'VariantCopy',
    12: 'VariantChangeType',
    148: 'SafeArrayPtrOfIndex',
    15: 'SafeArrayCreate',
    16: 'SafeArrayDestroy',
    17: 'SafeArrayGetDim',
    19: 'SafeArrayGetUBound',
    20: 'SafeArrayGetLBound',
    200: 'GetErrorInfo',
    23: 'SafeArrayAccessData',
    24: 'SafeArrayUnaccessData',
    26: 'SafeArrayPutElement',
    4: 'SysAllocStringLen',
    411: 'SafeArrayCreateVector',
    7: 'SysStringLen',
    77: 'SafeArrayGetVartype',
}
UNITS = {('oleaut32', name): ('winapi', 'automation') for name in AUTOMATION.values()}
for name in '''
    CryptVerifySignatureA CryptAcquireContextW CryptDecrypt CryptEnumProvidersW CryptExportKey CryptGetProvParam
    CryptGetUserKey CryptSetHashParam CryptSignHashW SystemFunction036'''.split():
    UNITS['advapi32', name] = 'winapi', 'providers'
for name in '''
    AllocateAndInitializeSid AllocateLocallyUniqueId BuildExplicitAccessWithNameW
    BuildSecurityDescriptorW BuildTrusteeWithSidW CloseServiceHandle
    ConvertStringSecurityDescriptorToSecurityDescriptorW CopySid CreateProcessWithLogonW
    DuplicateToken FreeSid GetEffectiveRightsFromAclW GetLengthSid GetNamedSecurityInfoW
    GetSidSubAuthorityCount GetSidSubAuthority GetTokenInformation ImpersonateLoggedOnUser LookupAccountSidW
    LookupPrivilegeValueW NotifyServiceStatusChangeW OpenSCManagerW OpenServiceW
    OpenThreadToken QueryServiceStatusEx RegisterServiceCtrlHandlerA RevertToSelf
    SetEntriesInAclW SetNamedSecurityInfoW SetServiceStatus StartServiceCtrlDispatcherA'''.split():
    UNITS['advapi32', name] = 'winapi', 'identity'
for name in '''
    CertAddEncodedCertificateToStore CertDuplicateCertificateContext
    CertGetCertificateContextProperty CertGetEnhancedKeyUsage CertGetIntendedKeyUsage
    CertOpenSystemStoreA CertOpenSystemStoreW CertVerifyCertificateChainPolicy
    CryptBinaryToStringA CryptEncodeObject'''.split():
    UNITS['crypt32', name] = 'winapi', 'providers'
for name in '''
    InitSecurityInterfaceW'''.split():
    UNITS['secur32', name] = 'winapi', 'providers'
for name in '''
    Tbsi_GetDeviceInfo'''.split():
    UNITS['tbs', name] = 'winapi', 'providers'
for name in '''
    CreateMemoryResourceNotification ExpandEnvironmentStringsW FlushConsoleInputBuffer
    FlushInstructionCache GetConsoleCP GetConsoleWindow GetErrorMode GetLargePageMinimum
    GetProcessHandleCount GetProcessWorkingSetSize GlobalReAlloc HeapLock HeapSetInformation
    HeapUnlock HeapWalk LocalReAlloc QueryMemoryResourceNotification ReadConsoleInputW
    SetConsoleTitleA SetConsoleTitleW SetConsoleWindowInfo SetHandleCount
    SetProcessWorkingSetSize VirtualQueryEx VirtualUnlock'''.split():
    UNITS['kernel32', name] = 'winapi', 'process_info'
for name in '''
    EnumDynamicTimeZoneInformation GetDynamicTimeZoneInformationEffectiveYears'''.split():
    UNITS['advapi32', name] = 'winapi', 'calendar'
for name in '''
    CompareFileTime CompareStringOrdinal EnumSystemLocalesA FileTimeToDosDateTime
    FileTimeToLocalFileTime GetCPInfoExW GetCurrencyFormatEx GetDateFormatA
    GetDynamicTimeZoneInformation GetGeoInfoW GetNumberFormatEx GetSystemTimeAdjustment
    GetThreadLocale GetTimeFormatA GetTimeZoneInformationForYear GetUserDefaultUILanguage
    GetUserGeoID GetUserPreferredUILanguages LCIDToLocaleName LocaleNameToLCID
    ResolveLocaleName TzSpecificLocalTimeToSystemTime VerLanguageNameW lstrcpyA lstrcpynA
    lstrcpynW'''.split():
    UNITS['kernel32', name] = 'winapi', 'calendar'
for name in '''
    DeregisterEventSource EnumerateTraceGuidsEx EventActivityIdControl EventRegister
    EventSetInformation EventUnregister EventWrite EventWriteEx EventWriteString
    EventWriteTransfer RegisterEventSourceW ReportEventW'''.split():
    UNITS['advapi32', name] = 'winapi', 'event_log'
for name in '''
    CreatePolygonRgn SetDIBitsToDevice AddFontMemResourceEx CreateFontW CreatePen CreateRoundRectRgn ExtTextOutW GetObjectA
    GetObjectW GetPixel GetTextExtentPoint32W LineTo MoveToEx Polygon PtInRegion
    RemoveFontMemResourceEx RoundRect SetBkColor SetTextAlign TextOutW'''.split():
    UNITS['gdi32', name] = 'gdi', 'drawing'
for name in '''
    UiaGetReservedNotSupportedValue UiaLookupId UiaClientsAreListening UiaDisconnectAllProviders UiaHostProviderFromHwnd
    UiaRaiseAutomationEvent UiaRaiseAutomationPropertyChangedEvent UiaRaiseNotificationEvent
    UiaRaiseStructureChangedEvent UiaReturnRawElementProvider'''.split():
    UNITS['uiautomationcore', name] = 'ui', 'dialogs'
for name in '''
    CreateIcon CreateCaret DestroyCaret GetMenuItemCount GetMenuItemRect RemoveMenu SetCaretPos SetMenuInfo
    TrackPopupMenuEx SetWindowsHookExA ToUnicodeEx MessageBeep
    LogicalToPhysicalPointForPerMonitorDPI PhysicalToLogicalPointForPerMonitorDPI
    AddClipboardFormatListener CheckDlgButton CopyImage CopyRect CreateDialogIndirectParamW
    CreateDialogParamW DestroyAcceleratorTable DialogBoxParamW DrawIconEx DrawStateW
    GetCaretBlinkTime GetDCEx GetDialogBaseUnits GetDlgItemTextW GetSysColor
    GetSysColorBrush GetSystemMenu InsertMenuItemW IsDialogMessageW IsDlgButtonChecked
    LoadAcceleratorsW LoadCursorFromFileW LoadImageW LoadStringW OffsetRect PrintWindow
    SendDlgItemMessageW SetDlgItemTextA SetDlgItemTextW TranslateAcceleratorW'''.split():
    UNITS['user32', name] = 'ui', 'dialogs'
for name in '''
    SetWindowTheme'''.split():
    UNITS['uxtheme', name] = 'ui', 'dialogs'

for library, pack, unit, symbols in (
    ('ole32','winapi','automation','GetErrorInfo SetErrorInfo'),
    ('oleaut32','winapi','automation','SysAllocString SysFreeString VariantClear VariantInit'),
    ('shcore','ui','display_config','GetDpiForMonitor SetProcessDpiAwareness'),
    ('dwmapi','ui','display_config','DwmEnableBlurBehindWindow'),
    ('user32','ui','display_config','ChangeDisplaySettingsA SetProcessDpiAwarenessContext EnableNonClientDpiScaling'),
    ('dwrite','ui','dialogs','DWriteCreateFactory'),
    ('advapi32','core','registry','RegOpenKeyW'),
    ('kernel32','core','exception','RtlRestoreContext'),
    ('kernel32','winapi','process_info','GetConsoleProcessList Module32FirstW Module32NextW '
        'PowerClearRequest PowerCreateRequest PowerSetRequest SetConsoleCP lstrlenW GetUserDefaultLangID'),
    ('advapi32','winapi','process_info','GetCurrentHwProfileA'),
    ('ntdll','winapi','nt_file','NtQueryInformationFile NtWriteFile RtlNtStatusToDosError'),
    ('shell32','winapi','shell_items','SHCreateItemFromParsingName SHGetPropertyStoreForWindow '
        'SetCurrentProcessExplicitAppUserModelID Shell_NotifyIconGetRect'),
    ('shlwapi','winapi','shell_items','SHLoadIndirectString SHStrDupW'),
):
    for name in symbols.split():
        UNITS[library,name] = pack,unit
