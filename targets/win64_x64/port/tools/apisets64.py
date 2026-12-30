"""Exact API-set facades. Preserve PE names and delegate to existing guest services."""

# Family and version are both significant. No DLL-wide prefix fallback.
SYSTEM = {
    'core-debug-l1-1-0': '''
    DebugBreak IsDebuggerPresent OutputDebugStringA OutputDebugStringW''',
    'core-errorhandling-l1-1-0': '''
    GetLastError RaiseException SetErrorMode SetLastError SetUnhandledExceptionFilter
    UnhandledExceptionFilter''',
    'core-file-l1-1-0': '''
    CreateDirectoryA CreateDirectoryW CreateFileA CreateFileW DeleteFileW FindClose
    FindFirstFileW FindNextFileW GetFileAttributesA GetFileAttributesW GetFileSize GetFileSizeEx
    GetFileType GetFullPathNameW ReadFile RemoveDirectoryW SetEndOfFile SetFileAttributesW
    SetFilePointer SetFilePointerEx SetFileTime WriteFile''',
    'core-handle-l1-1-0': '''
    CloseHandle DuplicateHandle''',
    'core-heap-l1-1-0': '''
    GetProcessHeap HeapAlloc HeapCreate HeapDestroy HeapFree HeapReAlloc''',
    'core-interlocked-l1-1-0': '''
    InitializeSListHead''',
    'core-io-l1-1-0': '''
    DeviceIoControl''',
    'core-libraryloader-l1-1-0': '''
    DisableThreadLibraryCalls FreeLibrary GetModuleFileNameW GetModuleHandleA GetModuleHandleExW
    GetModuleHandleW GetProcAddress LoadLibraryExA LoadLibraryExW LoadResource LockResource''',
    'core-localization-l1-1-0': '''
    LCMapStringEx LCMapStringW''',
    'core-localregistry-l1-1-0': '''
    RegCloseKey RegEnumKeyExW RegOpenKeyExA RegOpenKeyExW RegQueryInfoKeyW RegQueryValueExA
    RegQueryValueExW''',
    'core-memory-l1-1-0': '''
    CreateFileMappingW MapViewOfFile MapViewOfFileEx ReadProcessMemory UnmapViewOfFile
    VirtualAlloc VirtualFree VirtualProtect VirtualQuery VirtualQueryEx''',
    'core-misc-l1-1-0': '''
    FormatMessageW IsWow64Process LocalAlloc LocalFree Sleep lstrcmpiW''',
    'core-processenvironment-l1-1-0': '''
    ExpandEnvironmentStringsW GetEnvironmentVariableW SetEnvironmentVariableA''',
    'core-processthreads-l1-1-0': '''
    GetCurrentProcess GetCurrentProcessId GetCurrentThread GetCurrentThreadId GetPriorityClass
    GetThreadPriority OpenThreadToken ResumeThread SuspendThread TerminateProcess TlsAlloc
    TlsFree TlsGetValue TlsSetValue''',
    'core-profile-l1-1-0': '''
    QueryPerformanceCounter''',
    'core-rtlsupport-l1-1-0': '''
    RtlCaptureContext RtlLookupFunctionEntry RtlVirtualUnwind''',
    'core-string-l1-1-0': '''
    GetStringTypeW MultiByteToWideChar WideCharToMultiByte''',
    'core-synch-l1-1-0': '''
    AcquireSRWLockExclusive DeleteCriticalSection EnterCriticalSection InitializeCriticalSection
    InitializeCriticalSectionAndSpinCount InitializeCriticalSectionEx LeaveCriticalSection
    OpenProcess ReleaseSRWLockExclusive''',
    'core-synch-l1-2-0': '''
    InitOnceExecuteOnce''',
    'core-sysinfo-l1-1-0': '''
    GetSystemDirectoryW GetSystemInfo GetSystemTime GetSystemTimeAsFileTime GetTickCount
    GetVersionExA GetVersionExW SystemTimeToFileTime''',
    'core-util-l1-1-0': '''
    DecodePointer EncodePointer''',
    'security-base-l1-1-0': '''
    AccessCheck GetFileSecurityW ImpersonateSelf RevertToSelf''',
}

PRIVATE = '''
    ___lc_codepage_func ___lc_locale_name_func ___mb_cur_max_func __acrt_iob_func __pctype_func
    __std_exception_copy __std_exception_destroy __std_type_info_destroy_list
    __stdio_common_vfprintf __stdio_common_vsnprintf_s __stdio_common_vsnwprintf_s
    __stdio_common_vsprintf __stdio_common_vsprintf_s __stdio_common_vsscanf
    __stdio_common_vswprintf __stdio_common_vswprintf_s _atoi64 _callnewh _calloc_base _cexit
    _chsize_s _close _configure_narrow_argv _crt_atexit _errno _execute_onexit_table
    _filelengthi64 _fpclass _fullpath _get_osfhandle _initialize_narrow_environment
    _initialize_onexit_table _invalid_parameter_noinfo _invalid_parameter_noinfo_noreturn
    _itoa_s _lseeki64 _ltoa _mbscmp _mbstrlen _memicmp _open_osfhandle _purecall _read
    _register_onexit_function _seh_filter_dll _splitpath_s _strdup _stricmp _strlwr _strlwr_s
    _strnicmp _strtoui64 _wcsdup _wcsicmp _wcslwr _wcsnicmp _wctime64 _wdupenv_s _wfsopen
    _wfullpath _wgetenv _wmakepath_s _write _wsopen_s _wsplitpath_s _wtoi abort acos asin atan
    atan2 atof atoi atol bsearch calloc ceil cos cosh exp fclose fflush floor fmod fread free
    frexp fseek ftell getenv isalnum isalpha isdigit isspace iswprint iswspace iswxdigit
    isxdigit localeconv log malloc modf pow qsort realloc setlocale sin sinh sqrt strcat_s
    strcpy_s strncat_s strncpy_s strtod strtoul tan tanh terminate tolower toupper towlower
    wcscat_s wcscpy_s wcsncat_s wcsncpy_s wcstoul wmemcpy_s'''.split()

UNITS = {}


def add(dll, pack, unit, names):
    for name in names.split():
        UNITS[dll, name] = pack, unit


add('kernel32', 'core', 'core', 'CreateDirectoryA lstrcmpiA lstrcmpiW')
add('kernel32', 'core', 'mapping', 'MapViewOfFileEx')
add('advapi32', 'core', 'registry', 'RegQueryInfoKeyA')
add('ntdll', 'core', 'core', 'RtlCaptureContext')
add('ntdll', 'platform', 'platform', 'RtlRunOnceExecuteOnce')
add('ntdll', 'winapi', 'nt_file', 'NtClose NtCreateFile NtQueryVirtualMemory NtDeviceIoControlFile')
add('shell32', 'platform', 'platform', 'SHCreateDirectoryExA')
add('advapi32', 'winapi', 'identity', '''
    AccessCheck GetFileSecurityW ImpersonateSelf CredDeleteW CredFree CredReadW CredWriteW''')
add('secur32', 'winapi', 'identity', '''
    AcquireCredentialsHandleA CompleteAuthToken DeleteSecurityContext FreeCredentialsHandle
    InitializeSecurityContextA''')
add('crypt32', 'winapi', 'providers', 'CryptMsgGetParam')
add('user32', 'ui', 'display_config', 'GetMouseMovePointsEx LoadCursorFromFileA')
add('gdi32', 'gdi', 'drawing', 'CreatePatternBrush ExtEscape')
add('api-ms-win-eventing-provider-l1-1-0', 'winapi', 'event_log', '''
    EventActivityIdControl EventRegister EventUnregister EventWriteTransfer''')
add('dsound', 'audio', 'effects', 'GetDeviceID')

CRT = 'api-ms-win-crt-private-l1-1-0'
add(CRT, 'eh', 'vcruntime', '_CxxThrowException __CxxFrameHandler3 __unDName __uncaught_exception')
add(CRT, 'ucrt', 'ucrt', 'wcschr wcsrchr wcsstr')
for name in PRIVATE:
    language = name.startswith('__std_') or name == '_purecall'
    UNITS[CRT, '_o_'+name] = ('eh', 'vcruntime') if language else ('ucrt', 'ucrt')


def bind(units, resolve):
    for family, exports in SYSTEM.items():
        for name in exports.split():
            registry = family.startswith(('core-localregistry', 'security-base'))
            owner = 'advapi32' if registry or name == 'OpenThreadToken' else 'kernel32'
            pack = resolve(owner, name)
            units['api-ms-win-'+family, name] = units.get((owner, name), (pack, pack))
